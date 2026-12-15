// ntdll 補充家族（Windows SDK／WDK 公開語義），以既有服務轉接，回傳 NTSTATUS 且不改 LastError：
// - NtGetWriteWatch／NtResetWriteWatch（Zw* 同一實作）：kernel32 GetWriteWatch／ResetWriteWatch；只接受目前程序。
// - NtCreateSectionEx（Zw*）：沒有延伸參數、或只有 NUMA 節點 0 時等同 NtCreateSection。
// - RtlCreateUserStack／RtlFreeUserStack：保留 MaximumStackSize（依 ReserveAlignment 對齊），自頂端提交 CommittedStackSize，
//   保留空間足夠時下方加一個 guard page，填寫 INITIAL_TEB。
// - RtlWalkHeap：以 HeapWalk 列舉，RTL_HEAP_WALK_ENTRY 與 PROCESS_HEAP_ENTRY 互轉（BUSY／SEGMENT／UNCOMMITTED_RANGE）。
// - 偵錯資訊緩衝區：RtlCreateQueryDebugBuffer／RtlDestroyQueryDebugBuffer（保留整個檢視、資料按需提交）、RtlQueryProcessDebugInformation
//   （本程序的模組／MODULESEX／回溯／heap 摘要與項目／鎖／驗證器選項／CS 擁有者；其他程序 STATUS_NOT_SUPPORTED）、RtlQueryProcessHeapInformation。
// - RtlSetSearchPathMode：kernel32 SetSearchPathMode。
// - RtlCreateServiceSid：S-1-5-80-（大寫服務名稱 UTF-16LE 的 SHA-1，5 個 DWORD）。
// - RtlDeriveCapabilitySidsFromName：大寫能力名稱 UTF-16LE 的 SHA-256（8 個 DWORD），群組 SID S-1-5-32-…、能力 SID S-1-15-3-1024-…。
// - RtlFindMessage：LdrFindResource_U／LdrAccessResource 取得訊息表，依區塊與項目長度找出 MESSAGE_RESOURCE_ENTRY。
// - RtlPushFrame／RtlPopFrame／RtlGetFrame：TEB.ActiveFrame（x86 +0xFB0、x64 +0x17C0）的 TEB_ACTIVE_FRAME 串列（Previous 在 +指標寬度）。
// - RtlGetCurrentTransaction／RtlSetCurrentTransaction：TEB.CurrentTransactionHandle（x86 +0xFAC、x64 +0x17B8）。
// - NtAreMappedFilesTheSame（Zw*）：兩個位址所在映射的檔案相同為 STATUS_SUCCESS，不同檔案 STATUS_NOT_SAME_DEVICE，
//   未配置 STATUS_INVALID_ADDRESS，私有記憶體（非檔案映射）STATUS_CONFLICTING_ADDRESSES；沿用 GetMappedFileName 的映射查詢。
// - kernel32 Heap32First／Heap32Next：以 HeapWalk 列舉目前程序堆積的使用中與空閒區塊；HEAPENTRY32.dwResvd 保存目前序號，
//   Heap32Next 依此從頭找下一個。其他程序為 ERROR_ACCESS_DENIED，結束為 ERROR_NO_MORE_FILES。
// - ApiSetQueryApiSetPresence／Ex：與 IsApiSetImplemented 同一張 API Set 對應表；IsInSchema 為表中有對應，Present 再要求承接模組已內建。
// - NtAlertMultipleThreadByThreadId（Zw*）：對 MultipleThreadId 陣列逐一呼叫 NtAlertThreadByThreadId，回傳第一個失敗狀態。
// - RtlQueryPackageIdentity：沙箱程序沒有 MSIX 套件身分，與 GetCurrentPackageFullName 一致回 STATUS_NOT_FOUND，Packaged 為 FALSE。
// - 需要特權的系統控制（Nt*／Zw*）：先核對參數，再以目前有效權杖核對特權是否「已啟用」，未持有回 STATUS_PRIVILEGE_NOT_HELD。
//   NtShutdownSystem（SeShutdownPrivilege；ShutdownNoReboot／Reboot／PowerOff 轉 ExitWindowsEx 的 SHUTDOWN／REBOOT／POWEROFF）、
//   NtInitiatePowerAction（同一特權；PowerActionShutdown／ShutdownReset／ShutdownOff 走同一條關機路徑，None 成功，
//   Sleep／Hibernate 沒有可用的睡眠狀態回 STATUS_NOT_SUPPORTED）、NtLoadDriver／NtUnloadDriver（SeLoadDriverPrivilege；沙箱沒有
//   核心驅動程式載入器，持有特權時服務鍵一律 STATUS_OBJECT_NAME_NOT_FOUND）、NtCreatePagingFile（SeCreatePagefilePrivilege；
//   持有時沒有可設定的分頁檔，STATUS_NOT_SUPPORTED）、NtDisplayString（SeTcbPrivilege；持有時寫到標準錯誤輸出）、
//   NtSetLdtEntries（沒有可設定的 LDT，與 64 位元 Windows 相同回 STATUS_NOT_IMPLEMENTED）。
// - kernel32 AWE：AllocateUserPhysicalPages／AllocateUserPhysicalPagesNuma／FreeUserPhysicalPages／MapUserPhysicalPages。
//   依序核對程序 handle（只接受目前程序）、指標與 SeLockMemoryPrivilege（一般使用者權杖沒有，ERROR_PRIVILEGE_NOT_HELD）；
//   沒有 AWE 區域可對應，MapUserPhysicalPages 對任何位址都是 ERROR_INVALID_PARAMETER。持有特權時沒有可鎖定的實體頁配額，
//   配置以 ERROR_NO_SYSTEM_RESOURCES 失敗、頁數寫回 0。
// - NtSetInformationVirtualMemory（Zw*）：VmPrefetchInformation（0）轉 PrefetchVirtualMemory（旗標 ULONG 必須為 0）；其他類別 STATUS_INVALID_INFO_CLASS。
#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "message_table_entry.hpp"
#include "service_callback_task.hpp"
#include "x64arm/windows_api_sets.hpp"
#include "x64arm/windows_version.hpp"
#include <openssl/evp.h>
#include <algorithm>

namespace x64arm {
namespace {
constexpr std::uint32_t status_invalid_parameter=0xc000000dU,status_invalid_handle=0xc0000008U,status_no_memory=0xc0000017U;
constexpr std::uint32_t status_buffer_too_small=0xc0000023U,status_no_more_entries=0x8000001aU,status_message_not_found=0xc0000109U,status_access_denied=0xc0000022U;
template<std::size_t N> std::optional<std::array<std::uint8_t,N>> digest(const EVP_MD* method,std::span<const std::uint8_t> data){
    std::array<std::uint8_t,N> out{};unsigned length=0;
    if(EVP_Digest(data.data(),data.size(),out.data(),&length,method,nullptr)!=1 || length!=N)return std::nullopt;
    return out;
}
std::uint64_t round_up(std::uint64_t value,std::uint64_t unit){return unit?(value+unit-1)/unit*unit:value;}
}
std::span<const WindowsServiceDescriptor> ntdll_extras_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"ntdll.dll","NtGetWriteWatch",7,0,0,0x2},{"ntdll.dll","ZwGetWriteWatch",7,0,0,0x2},{"ntdll.dll","NtResetWriteWatch",3},{"ntdll.dll","ZwResetWriteWatch",3},
        {"ntdll.dll","NtCreateSectionEx",9,0,0,0x132},{"ntdll.dll","ZwCreateSectionEx",9,0,0,0x132},
        {"ntdll.dll","RtlCreateUserStack",6},{"ntdll.dll","RtlFreeUserStack",1},{"ntdll.dll","RtlWalkHeap",2},
        {"ntdll.dll","RtlCreateQueryDebugBuffer",2,0,0,0x3},{"ntdll.dll","RtlDestroyQueryDebugBuffer",1},{"ntdll.dll","RtlQueryProcessDebugInformation",3,0,0,0x2},
        {"ntdll.dll","RtlQueryProcessHeapInformation",1},
        {"ntdll.dll","RtlSetSearchPathMode",1,0,0,0x1},
        {"ntdll.dll","RtlCreateServiceSid",3},{"ntdll.dll","RtlDeriveCapabilitySidsFromName",3},{"ntdll.dll","RtlFindMessage",5,0,0,0xe},
        {"ntdll.dll","RtlPushFrame",1},{"ntdll.dll","RtlPopFrame",1},{"ntdll.dll","RtlGetFrame",0},{"ntdll.dll","RtlGetCurrentTransaction",0},{"ntdll.dll","RtlSetCurrentTransaction",1},
        {"ntdll.dll","NtAreMappedFilesTheSame",2},{"ntdll.dll","ZwAreMappedFilesTheSame",2},{"kernel32.dll","Heap32First",3},{"kernel32.dll","Heap32Next",1},
        {"ntdll.dll","ApiSetQueryApiSetPresence",2},{"ntdll.dll","ApiSetQueryApiSetPresenceEx",3},
        {"ntdll.dll","NtAlertMultipleThreadByThreadId",4,0,0,0xa},{"ntdll.dll","ZwAlertMultipleThreadByThreadId",4,0,0,0xa},{"ntdll.dll","RtlQueryPackageIdentity",6},
        {"ntdll.dll","NtSetInformationVirtualMemory",6,0,0,0x22},{"ntdll.dll","ZwSetInformationVirtualMemory",6,0,0,0x22},
        {"ntdll.dll","NtShutdownSystem",1},{"ntdll.dll","ZwShutdownSystem",1},{"ntdll.dll","NtInitiatePowerAction",4},{"ntdll.dll","ZwInitiatePowerAction",4},
        {"ntdll.dll","NtLoadDriver",1},{"ntdll.dll","ZwLoadDriver",1},{"ntdll.dll","NtUnloadDriver",1},{"ntdll.dll","ZwUnloadDriver",1},
        {"ntdll.dll","NtCreatePagingFile",4},{"ntdll.dll","ZwCreatePagingFile",4},{"ntdll.dll","NtDisplayString",1},{"ntdll.dll","ZwDisplayString",1},
        {"ntdll.dll","NtSetLdtEntries",6},{"ntdll.dll","ZwSetLdtEntries",6},
        {"kernel32.dll","AllocateUserPhysicalPages",3},{"kernel32.dll","AllocateUserPhysicalPagesNuma",4},{"kernel32.dll","FreeUserPhysicalPages",3},
        {"kernel32.dll","MapUserPhysicalPages",3},{"kernel32.dll","MapUserPhysicalPagesScatter",3},
        {"ntdll.dll","NtMapUserPhysicalPagesScatter",3},{"ntdll.dll","ZwMapUserPhysicalPagesScatter",3}};
    return table;
}
std::optional<std::uint32_t> WindowsServices::invoke_ntdll_extras(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    return nested_continuation(state,memory,"ntdll 補充",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
        const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        auto name=service.symbol;if(name.starts_with("Zw"))name.remove_prefix(2);else if(name.starts_with("Nt"))name.remove_prefix(2);
        std::vector<std::uint64_t> blocks;
        struct Release {WindowsServices& self;GuestMemory& m;GuestState& s;std::vector<std::uint64_t>& blocks;~Release(){for(const auto block:blocks)(void)self.free_heap(m,block,s);}} release{*this,m,s,blocks};
        const auto scratch=[&](std::size_t size)->std::uint64_t{const auto block=allocate_heap(m,std::max<std::size_t>(size,1));if(!block)throw std::bad_alloc{};m.fill(GuestAddress{block},0,std::max<std::size_t>(size,1));blocks.push_back(block);return block;};
        const auto entry=[&](std::string_view dll,std::string_view symbol){return resolve(dll,symbol).value;};
        // 轉接的 Win32 函式會設定 LastError；Nt／Rtl 介面不改 LastError，結束時還原。
        const auto teb=x86_?s.fs_base:s.gs_base;const auto error_at=teb+(x86_?0x34U:0x68U);
        const auto saved_error=m.load(GuestAddress{error_at},32);
        const auto last_error=[&]{return static_cast<std::uint32_t>(m.load(GuestAddress{error_at},32));};
        // 協調者的 last_error_ 快取與 TEB 都要還原（直譯模式的 GetLastError 讀快取）。
        const auto done=[&](std::uint64_t value){m.store(GuestAddress{error_at},32,saved_error);last_error_=static_cast<std::uint32_t>(saved_error);return finish(value);};
        const auto win32=[&](std::string_view dll,std::string_view symbol,std::vector<std::uint64_t> arguments)->service_callback::Task<std::uint64_t>{
            co_return co_await service_callback::call_value(entry(dll,symbol),std::move(arguments));
        };

        // TEB_ACTIVE_FRAME 串列與目前交易 handle：只讀寫目前執行緒的 TEB 欄位。
        const auto active_frame=teb+(x86_?0xfb0U:0x17c0U),current_transaction=teb+(x86_?0xfacU:0x17b8U);
        if(name=="RtlGetFrame")co_return done(m.load(GuestAddress{active_frame},bits));
        if(name=="ApiSetQueryApiSetPresence" || name=="ApiSetQueryApiSetPresenceEx"){
            // (PCUNICODE_STRING Namespace, [PBOOLEAN IsInSchema,] PBOOLEAN Present)
            const bool extended=name.ends_with("Ex");const auto present_at=call(extended?2:1),schema_at=extended?call(1):0;
            if(!call(0) || !present_at || (extended && !schema_at))co_return done(status_invalid_parameter);
            const auto length=static_cast<std::uint32_t>(m.load(GuestAddress{call(0)},16));const auto buffer=m.load(GuestAddress{call(0)+unit},bits);
            if(length%2 || length>512 || (length && !buffer))co_return done(status_invalid_parameter);
            std::string contract;for(std::uint32_t i=0;i<length;i+=2){auto c=static_cast<char16_t>(m.load(GuestAddress{buffer+i},16));if(c>=u'A' && c<=u'Z')c=static_cast<char16_t>(c+32);
                if(c>0x7f)co_return done(status_invalid_parameter);contract.push_back(static_cast<char>(c));}
            if(!contract.ends_with(".dll"))contract+=".dll";
            const bool in_schema=windows_api_set_contract(contract)!=nullptr;
            const bool present=in_schema && builtin_module(contract);
            m.check(GuestAddress{present_at},1,Access::Write);
            if(extended)m.check(GuestAddress{schema_at},1,Access::Write);
            if(extended)m.store(GuestAddress{schema_at},8,in_schema);
            m.store(GuestAddress{present_at},8,present);
            co_return done(0);
        }
        // 需要特權的系統控制：參數 → 特權（須已啟用）→ 動作。
        constexpr std::uint32_t privilege_not_held=0xc0000061U,not_supported=0xc00000bbU,not_implemented=0xc0000002U,access_violation_status=0xc0000005U;
        const auto privileged=[&](std::uint64_t luid){return runtime_.token_objects.at(effective_token_id()).has_privilege(luid,true);};
        // UNICODE_STRING 參數：指標、長度（偶數、不超過 MaximumLength）與緩衝區可讀。
        const auto unicode_argument=[&](std::uint64_t at)->std::optional<std::u16string>{
            if(!at)return std::nullopt;
            const auto length=static_cast<std::uint32_t>(m.load(GuestAddress{at},16)),maximum=static_cast<std::uint32_t>(m.load(GuestAddress{at+2},16));
            const auto buffer=m.load(GuestAddress{at+unit},bits);
            if(length%2 || length>maximum || (length && !buffer))return std::nullopt;
            std::u16string text;for(std::uint32_t i=0;i<length;i+=2)text.push_back(static_cast<char16_t>(m.load(GuestAddress{buffer+i},16)));
            return text;
        };
        if(name=="ShutdownSystem" || name=="InitiatePowerAction"){
            // SHUTDOWN_ACTION：0 NoReboot、1 Reboot、2 PowerOff。POWER_ACTION：0 None、2 Sleep、3 Hibernate、4 Shutdown、5 ShutdownReset、6 ShutdownOff。
            const bool power=name=="InitiatePowerAction";const auto action=static_cast<std::uint32_t>(call(0));
            if(power?(action>7 || static_cast<std::uint32_t>(call(1))>7):action>2)co_return done(status_invalid_parameter);
            if(!privileged(19))co_return done(privilege_not_held);
            if(power && action==0)co_return done(0);
            if(power && action<4)co_return done(not_supported);
            if(power && action==7)co_return done(not_supported); // PowerActionWarmEject：沒有可退出的裝置。
            const auto kind=power?action-4:action;
            const std::uint64_t flags=kind==1?2U:kind==2?8U:1U; // EWX_REBOOT／EWX_POWEROFF／EWX_SHUTDOWN
            const auto ok=co_await win32("user32.dll","ExitWindowsEx",{flags,0});
            co_return done(ok?0U:last_error()==1314?privilege_not_held:0xc0000001U);
        }
        if(name=="LoadDriver" || name=="UnloadDriver"){
            std::optional<std::u16string> service_key;
            try{service_key=unicode_argument(call(0));}catch(const MemoryFault&){co_return done(access_violation_status);}
            if(!service_key)co_return done(status_invalid_parameter);
            if(!privileged(10))co_return done(privilege_not_held);
            co_return done(0xc0000034U); // STATUS_OBJECT_NAME_NOT_FOUND：沒有核心驅動程式服務可載入。
        }
        if(name=="CreatePagingFile"){
            // (PUNICODE_STRING PageFileName, PLARGE_INTEGER MinimumSize, PLARGE_INTEGER MaximumSize, ULONG Priority)
            try{
                if(!unicode_argument(call(0)) || !call(1) || !call(2))co_return done(status_invalid_parameter);
                if(m.load(GuestAddress{call(1)},64)>m.load(GuestAddress{call(2)},64))co_return done(status_invalid_parameter);
            }catch(const MemoryFault&){co_return done(access_violation_status);}
            if(!privileged(15))co_return done(privilege_not_held);
            co_return done(not_supported);
        }
        if(name=="DisplayString"){
            std::optional<std::u16string> text;
            try{text=unicode_argument(call(0));}catch(const MemoryFault&){co_return done(access_violation_status);}
            if(!text)co_return done(status_invalid_parameter);
            if(!privileged(7))co_return done(privilege_not_held);
            const auto bytes=utf16_to_utf8(*text);std::fwrite(bytes.data(),1,bytes.size(),stderr);
            co_return done(0);
        }
        if(name=="SetLdtEntries")co_return done(not_implemented);
        // (PVOID* VirtualAddresses, ULONG_PTR NumberOfPages, PULONG_PTR PageArray)：同 MapUserPhysicalPages，沒有 AWE 區域可對應。
        if(name=="NtMapUserPhysicalPagesScatter" || name=="ZwMapUserPhysicalPagesScatter")co_return done(status_invalid_parameter);
        if(name=="AllocateUserPhysicalPages" || name=="AllocateUserPhysicalPagesNuma" || name=="FreeUserPhysicalPages" || name=="MapUserPhysicalPages" || name=="MapUserPhysicalPagesScatter"){
            // Win32 介面：BOOL＋LastError（不經 done 還原）。
            const auto fail=[&](std::uint32_t error){m.store(GuestAddress{error_at},32,error);last_error_=error;return finish(0);};
            if(name=="MapUserPhysicalPages" || name=="MapUserPhysicalPagesScatter"){
                // (PVOID VirtualAddress, ULONG_PTR NumberOfPages, PULONG_PTR PageArray)：位址必須落在 MEM_PHYSICAL 配置的 AWE 區域內。
                co_return fail(87);
            }
            if(!current_process_handle(call(0)))co_return fail(process_object_type(call(0))==u"Process"?5U:6U);
            if(!call(1) || !call(2))co_return fail(87);
            std::uint64_t pages=0;
            try{pages=m.load(GuestAddress{call(1)},bits);m.check(GuestAddress{call(1)},unit,Access::Write);if(pages)m.check(GuestAddress{call(2)},unit,name=="FreeUserPhysicalPages"?Access::Read:Access::Write);}
            catch(const MemoryFault&){co_return fail(998);}
            if(name=="AllocateUserPhysicalPagesNuma" && static_cast<std::uint32_t>(call(3))!=UINT32_MAX && static_cast<std::uint32_t>(call(3))!=0)co_return fail(87);
            if(!privileged(4))co_return fail(1314);
            if(name=="FreeUserPhysicalPages"){if(pages)co_return fail(87);co_return finish(1);} // 沒有配置過的頁框可釋放。
            m.store(GuestAddress{call(1)},bits,0);
            co_return fail(1450);
        }
        if(name=="AlertMultipleThreadByThreadId"){
            const auto ids=call(0);const auto count=static_cast<std::uint32_t>(call(1));
            if(count && !ids)co_return done(status_invalid_parameter);if(count>1024)co_return done(status_invalid_parameter);
            std::uint32_t status=0;
            for(std::uint32_t i=0;i<count;++i){const auto id=m.load(GuestAddress{ids+std::uint64_t{i}*unit},bits);
                const auto result=static_cast<std::uint32_t>(co_await win32("ntdll.dll","NtAlertThreadByThreadId",{id}));if(result && !status)status=result;}
            co_return done(status);
        }
        if(name=="RtlQueryPackageIdentity"){
            // (TokenObject, PackageFullName, PackageSize*, AppId, AppIdSize*, Packaged*)
            if(call(5))m.store(GuestAddress{call(5)},8,0);
            co_return done(0xc0000225U); // STATUS_NOT_FOUND
        }
        if(name=="SetInformationVirtualMemory"){
            // (ProcessHandle, VmInformationClass, NumberOfEntries, VirtualAddresses, VmInformation, VmInformationLength)
            const auto kind=static_cast<std::uint32_t>(call(1)),length=static_cast<std::uint32_t>(call(5));
            if(kind!=0)co_return done(0xc0000003U); // STATUS_INVALID_INFO_CLASS
            if(length!=4)co_return done(0xc0000004U); // STATUS_INFO_LENGTH_MISMATCH
            if(!call(4))co_return done(status_invalid_parameter);
            const auto flags=static_cast<std::uint32_t>(m.load(GuestAddress{call(4)},32));if(flags)co_return done(status_invalid_parameter);
            if(co_await win32("kernel32.dll","PrefetchVirtualMemory",{call(0),call(2),call(3),0})&UINT32_MAX)co_return done(0);
            const auto error=last_error();
            co_return done(error==5?status_access_denied:error==6?status_invalid_handle:error==8?status_no_memory:error==50?0xc00000bbU:status_invalid_parameter);
        }
        if(name=="RtlPushFrame"){if(call(0)){m.store(GuestAddress{call(0)+unit},bits,m.load(GuestAddress{active_frame},bits));m.store(GuestAddress{active_frame},bits,call(0));}co_return done(0);}
        if(name=="RtlPopFrame"){if(call(0))m.store(GuestAddress{active_frame},bits,m.load(GuestAddress{call(0)+unit},bits));co_return done(0);}
        if(name=="RtlGetCurrentTransaction")co_return done(m.load(GuestAddress{current_transaction},bits));
        if(name=="RtlSetCurrentTransaction"){m.store(GuestAddress{current_transaction},bits,call(0));co_return done(1);}
        if(name=="AreMappedFilesTheSame"){
            constexpr std::uint32_t status_invalid_address=0xc0000141U,status_conflicting_addresses=0xc0000018U,status_not_same_device=0xc00000d4U;
            if(!m.query(GuestAddress{call(0)}) || !m.query(GuestAddress{call(1)}))co_return done(status_invalid_address);
            auto first=mapped_file_name(call(0)),second=mapped_file_name(call(1));if(first.empty() || second.empty())co_return done(status_conflicting_addresses);
            for(auto* text:{&first,&second})for(auto& c:*text)c=unicode_case_unit(c,true);
            co_return done(first==second?0U:status_not_same_device);
        }
        if(name=="Heap32First" || name=="Heap32Next"){
            // HEAPENTRY32：dwSize、hHandle、dwAddress、dwBlockSize（皆為指標寬度）、dwFlags、dwLockCount、dwResvd、th32ProcessID（DWORD）、th32HeapID。
            const auto win32_fail=[&](std::uint32_t code){m.store(GuestAddress{error_at},32,code);last_error_=code;return finish(0);};
            const auto entry_out=call(0);const unsigned entry_size=x86_?36U:56U,flags_at=4*unit,index_at=4*unit+8,process_at=4*unit+12,heap_at=4*unit+16;
            if(!entry_out)co_return win32_fail(87);if(m.load(GuestAddress{entry_out},bits)<entry_size)co_return win32_fail(24);
            const bool first=name=="Heap32First";const auto process=first?static_cast<std::uint32_t>(call(1)):static_cast<std::uint32_t>(m.load(GuestAddress{entry_out+process_at},32));
            const auto heap=first?call(2):m.load(GuestAddress{entry_out+heap_at},bits);const std::uint32_t wanted=first?0U:static_cast<std::uint32_t>(m.load(GuestAddress{entry_out+index_at},32))+1U;
            if(process && process!=process_id())co_return win32_fail(5);
            // PROCESS_HEAP_ENTRY 走訪：略過區域與未提交範圍，使用中與空閒區塊依序編號。
            const unsigned walk_size=x86_?28U:40U,handle_at=x86_?12U:16U;const auto walk=scratch(walk_size);std::uint32_t index=0;
            for(;;){
                if(!co_await win32("kernel32.dll","HeapWalk",{heap,walk})){const auto error=last_error();co_return win32_fail(error==259U?18U:error==6U?87U:error);}
                const auto flags=static_cast<std::uint32_t>(m.load(GuestAddress{walk+unit+6},16));if(flags&3U)continue;
                if(index++!=wanted)continue;
                const auto address=m.load(GuestAddress{walk},bits);const bool moveable=(flags&0x10U)!=0;
                m.store(GuestAddress{entry_out+unit},bits,moveable?m.load(GuestAddress{walk+handle_at},bits):address);m.store(GuestAddress{entry_out+2*unit},bits,address);
                m.store(GuestAddress{entry_out+3*unit},bits,m.load(GuestAddress{walk+unit},32));m.store(GuestAddress{entry_out+flags_at},32,(flags&4U)?(moveable?4U:1U):2U);
                m.store(GuestAddress{entry_out+flags_at+4},32,0);m.store(GuestAddress{entry_out+index_at},32,wanted);m.store(GuestAddress{entry_out+process_at},32,process_id());
                m.store(GuestAddress{entry_out+heap_at},bits,heap);co_return done(1);
            }
        }
        if(name=="GetWriteWatch" || name=="ResetWriteWatch"){
            if(!current_process_handle(call(0)))co_return done(status_invalid_handle);
            const auto result=name=="GetWriteWatch"?co_await win32("kernel32.dll","GetWriteWatch",{call(1),call(2),call(3),call(4),call(5),call(6)})
                :co_await win32("kernel32.dll","ResetWriteWatch",{call(1),call(2)});
            co_return done(static_cast<std::uint32_t>(result)?status_invalid_parameter:0U);
        }
        if(name=="CreateSectionEx"){
            // MEM_EXTENDED_PARAMETER：16 bytes，低 8 位元為型別；NUMA 節點（2）只接受 0。
            const auto parameters=call(7);const auto count=static_cast<std::uint32_t>(call(8));
            if(count && !parameters)co_return done(status_invalid_parameter);
            for(std::uint32_t i=0;i<count && i<64;++i){
                const auto type=m.load(GuestAddress{parameters+i*16U},8);const auto value=m.load(GuestAddress{parameters+i*16U+8},32);
                if(type!=2 || value!=0)co_return done(status_invalid_parameter);
            }
            if(count>64)co_return done(status_invalid_parameter);
            co_return done(static_cast<std::uint32_t>(co_await service_callback::call(entry("ntdll.dll","NtCreateSection"),{call(0),call(1),call(2),call(3),call(4),call(5),call(6)})));
        }
        if(name=="RtlCreateUserStack"){
            const auto page=call(3)?call(3):4096U,alignment=call(4)?call(4):65536U;const auto initial=call(5);
            if(!initial || (page&(page-1)) || (alignment&(alignment-1)))co_return done(status_invalid_parameter);
            auto maximum=call(1)?call(1):(runtime_.image.stack_size?runtime_.image.stack_size:UINT64_C(0x100000));
            auto commit=round_up(call(0)?call(0):page,page);
            if(commit>=maximum)maximum=round_up(commit,0x100000);
            maximum=round_up(maximum,alignment);
            if(maximum>(x86_?UINT64_C(0x40000000):UINT64_C(0x100000000)))co_return done(status_no_memory);
            const auto base=co_await win32("kernel32.dll","VirtualAlloc",{0,maximum,0x2000,4});
            if(!base)co_return done(status_no_memory);
            const bool guard=maximum-commit>=page;
            const auto low=base+maximum-commit-(guard?page:0);
            if(!co_await win32("kernel32.dll","VirtualAlloc",{low,commit+(guard?page:0),0x1000,4})){
                (void)co_await win32("kernel32.dll","VirtualFree",{base,0,0x8000});co_return done(status_no_memory);
            }
            if(guard){const auto old=scratch(4);(void)co_await win32("kernel32.dll","VirtualProtect",{low,page,0x104,old});}
            // INITIAL_TEB {OldStackBase, OldStackLimit, StackBase, StackLimit, StackAllocationBase}。
            const std::array<std::uint64_t,5> values{0,0,base+maximum,base+maximum-commit,base};
            for(unsigned i=0;i<5;++i)m.store(GuestAddress{initial+i*unit},bits,values[i]);
            co_return done(0);
        }
        if(name=="RtlFreeUserStack"){if(call(0))(void)co_await win32("kernel32.dll","VirtualFree",{call(0),0,0x8000});co_return done(0);}
        if(name=="RtlCreateQueryDebugBuffer" || name=="RtlDestroyQueryDebugBuffer" || name=="RtlQueryProcessDebugInformation" || name=="RtlQueryProcessHeapInformation")try{
            // RTL_DEBUG_INFORMATION：26 個指標寬度欄位（x86 0x68、x64 0xD0 位元組），i 號欄位在 i×指標寬度（Flags 等 ULONG 欄位放在自己的槽內）。
            // 1 ViewBaseClient、2 ViewBaseTarget、6 TargetProcessId、8 Flags、9 OffsetFree、10 CommitSize、11 ViewSize、12 Modules、13 BackTraces、
            // 14 Heaps、15 Locks、16 SpecificHeap、18 VerifierOptions、19 ProcessHeap、20 CriticalSectionHandle、21 CriticalSectionOwnerThread。
            const auto field=[&](std::uint64_t buffer,unsigned index){return GuestAddress{buffer+index*unit};};
            const std::uint64_t header=26U*unit;constexpr std::uint64_t grain=0x10000;
            if(name=="RtlCreateQueryDebugBuffer"){
                // (MaximumCommit, UseEventPair)：保留整個檢視（0 為 16 MiB），先提交標頭所在的 64 KiB；資料自 OffsetFree 往後配置並按需提交。
                // 只查詢本程序，不需要與目標程序同步的事件組（EventPair 欄位保持 NULL）。
                const auto requested=static_cast<std::uint32_t>(call(0));
                const auto view=std::max<std::uint64_t>(requested?round_up(requested,grain):UINT64_C(0x1000000),grain);
                const auto base=co_await win32("kernel32.dll","VirtualAlloc",{0,view,0x2000,4});
                if(!base)co_return done(0);
                if(!co_await win32("kernel32.dll","VirtualAlloc",{base,grain,0x1000,4})){(void)co_await win32("kernel32.dll","VirtualFree",{base,0,0x8000});co_return done(0);}
                m.store(field(base,1),bits,base);m.store(field(base,2),bits,base);
                m.store(field(base,9),bits,header);m.store(field(base,10),bits,grain);m.store(field(base,11),bits,view);
                debug_buffers_[base]={view,grain};co_return done(base);
            }
            const auto buffer=call(name=="RtlQueryProcessDebugInformation"?2:0);
            if(!buffer || !debug_buffers_.contains(buffer))co_return done(status_invalid_parameter);
            if(name=="RtlDestroyQueryDebugBuffer"){
                debug_buffers_.erase(buffer);(void)co_await win32("kernel32.dll","VirtualFree",{buffer,0,0x8000});co_return done(0);
            }
            // 自 OffsetFree 配置一段（8 位元組對齊、清零）；超過已提交範圍時以 64 KiB 為單位提交，超出保留大小（或緩衝區已銷毀）回 0。
            // 保留與提交大小以宿主紀錄為準，不信任客體可改寫的 ViewSize／CommitSize 欄位。
            const auto reserve=[&](std::uint64_t bytes)->service_callback::Task<std::uint64_t>{
                auto found=debug_buffers_.find(buffer);if(found==debug_buffers_.end())co_return 0;
                const auto [view,committed]=found->second;
                const auto offset=round_up(std::max<std::uint64_t>(m.load(field(buffer,9),bits),header),8);
                if(offset>view || bytes>view-offset)co_return 0;
                const auto end=offset+bytes;
                if(end>committed){
                    const auto next=std::min<std::uint64_t>(round_up(end,grain),view);
                    if(!co_await win32("kernel32.dll","VirtualAlloc",{buffer+committed,next-committed,0x1000,4}))co_return 0;
                    found=debug_buffers_.find(buffer);if(found==debug_buffers_.end())co_return 0;
                    found->second.second=std::max(found->second.second,next);m.store(field(buffer,10),bits,found->second.second);
                }
                m.store(field(buffer,9),bits,end);if(bytes)m.fill(GuestAddress{buffer+offset},0,bytes);co_return buffer+offset;
            };
            // RTL_PROCESS_HEAPS {ULONG NumberOfHeaps; RTL_HEAP_INFORMATION Heaps[]}：每個 heap 在 HeapLock 下以 heap_blocks 一次列出使用中區塊
            // （與 HeapWalk 相同的歸屬規則，只走訪一次），累計使用中位元組；HEAP_ENTRIES（0x10）另列 RTL_HEAP_ENTRY。引擎 heap 沒有可列舉的
            // 空閒區塊、區段與未提交範圍，HEAP_SEGMENTS（0x200）因此沒有項目，已提交量以區塊加標頭估計。Flags 取自引擎寫在 HEAP 標頭的旗標
            // （x86 +0x40、x64 +0x70），EntryOverhead 為 Windows 的區塊標頭大小（x86 8、x64 16）。沒有 heap 標籤，NumberOfTags 為 0。
            // Windows 11（22000）起 RTL_HEAP_INFORMATION 末端多一個 HeapTag。
            const auto query_heaps=[&](std::uint32_t flags)->service_callback::Task<std::uint32_t>{
                std::vector<std::uint64_t> heaps;
                for(unsigned attempt=0;attempt<4 && heaps.empty();++attempt){
                    const auto count=static_cast<std::uint32_t>(co_await win32("kernel32.dll","GetProcessHeaps",{0,0}));
                    if(!count)break;
                    const auto list=scratch(std::uint64_t{count}*unit);
                    const auto got=static_cast<std::uint32_t>(co_await win32("kernel32.dll","GetProcessHeaps",{count,list}));
                    if(got>count)continue;
                    for(std::uint32_t i=0;i<got;++i)heaps.push_back(m.load(GuestAddress{list+i*unit},bits));
                }
                if(const auto specific=m.load(field(buffer,16),bits))std::erase_if(heaps,[&](std::uint64_t heap){return heap!=specific;});
                const bool tagged=windows_version_build>=22000;
                const unsigned info=x86_?(tagged?72U:64U):(tagged?96U:88U),table_header=(!x86_ || tagged)?8U:4U,entry_bytes=x86_?16U:32U,overhead=x86_?8U:16U;
                const auto table=co_await reserve(table_header+heaps.size()*info);if(!table)co_return status_no_memory;
                const bool entries=(flags&0x10U)!=0;std::size_t written=0;
                for(const auto heap:heaps){
                    // 取得清單後已被 HeapDestroy 的 heap 不列出（Windows 持 heap 清單鎖列舉，不會看到它）。
                    if(heap!=process_heap && !runtime_.private_heaps.contains(heap))continue;
                    // 不序列化的 heap 不能鎖定（HeapLock 失敗），照樣列舉；鎖定期間 x64 客體的快速配置路徑改走服務。
                    const bool locked=static_cast<std::uint32_t>(co_await win32("kernel32.dll","HeapLock",{heap}))!=0;
                    std::vector<std::pair<std::uint64_t,std::uint64_t>> blocks;
                    if(heap==process_heap || runtime_.private_heaps.contains(heap))blocks=heap_blocks(m,heap);
                    else {if(locked)(void)co_await win32("kernel32.dll","HeapUnlock",{heap});continue;}
                    if(locked)(void)co_await win32("kernel32.dll","HeapUnlock",{heap});
                    std::uint64_t allocated=0;for(const auto& block:blocks)allocated+=block.second;
                    std::uint32_t heap_flags=2U;
                    try{heap_flags=static_cast<std::uint32_t>(m.load(GuestAddress{heap+(x86_?0x40U:0x70U)},32));}catch(const MemoryFault&){}
                    std::uint64_t entries_at=0;
                    if(entries && !blocks.empty()){
                        entries_at=co_await reserve(blocks.size()*entry_bytes);if(!entries_at)co_return status_no_memory;
                        // RTL_HEAP_ENTRY {Size, USHORT Flags（RTL_HEAP_BUSY）, USHORT AllocatorBackTraceIndex, union {Settable, ULONG Tag}}。
                        for(std::size_t i=0;i<blocks.size();++i){
                            const auto at=entries_at+i*entry_bytes;
                            m.store(GuestAddress{at},bits,blocks[i].second);m.store(GuestAddress{at+unit},16,1);
                        }
                    }
                    // RTL_HEAP_INFORMATION {BaseAddress, Flags, EntryOverhead, CreatorBackTraceIndex, BytesAllocated, BytesCommitted, NumberOfTags,
                    // NumberOfEntries, NumberOfPseudoTags, PseudoTagGranularity, Reserved[5], Tags, Entries[, HeapTag]}。
                    const auto at=table+table_header+written++*info;
                    m.store(GuestAddress{at},bits,heap);m.store(GuestAddress{at+unit},32,heap_flags);m.store(GuestAddress{at+unit+4},16,overhead);
                    m.store(GuestAddress{at+unit+8},bits,allocated);m.store(GuestAddress{at+2*unit+8},bits,allocated+blocks.size()*overhead);
                    m.store(GuestAddress{at+3*unit+12},32,entries_at?blocks.size():0);m.store(GuestAddress{at+(x86_?60U:80U)},bits,entries_at);
                }
                m.store(GuestAddress{table},32,written);m.store(field(buffer,14),bits,table);co_return 0;
            };
            if(name=="RtlQueryProcessHeapInformation")co_return done(co_await query_heaps(static_cast<std::uint32_t>(m.load(field(buffer,8),32))));
            // RtlQueryProcessDebugInformation(UniqueProcessId, Flags, Buffer)：每次查詢從標頭之後重新配置，清除上一輪的結果指標。
            const auto pid=call(0);const auto flags=static_cast<std::uint32_t>(call(1));
            if(pid!=process_id()){
                // 其他程序：Windows 在目標建立遠端執行緒、以共用檢視交回結果；本引擎沒有跨程序的 heap／模組內省（Toolhelp 與
                // EnumProcessModules 同樣只支援本程序），存在的程序回 STATUS_NOT_SUPPORTED。
                if(pid>>32)co_return done(0xc000000bU);
                const auto handle=co_await win32("kernel32.dll","OpenProcess",{0x1000,0,pid});
                if(!handle)co_return done(0xc000000bU); // STATUS_INVALID_CID
                (void)co_await win32("kernel32.dll","CloseHandle",{handle});co_return done(not_supported);
            }
            m.store(field(buffer,6),bits,pid);m.store(field(buffer,8),bits,flags);m.store(field(buffer,9),bits,header);
            for(const unsigned index:{12U,13U,14U,15U,18U})m.store(field(buffer,index),bits,0);
            m.store(field(buffer,19),bits,co_await win32("kernel32.dll","GetProcessHeap",{}));
            // 模組：MODULES（0x1）為 LdrQueryProcessModuleInformation 的 RTL_PROCESS_MODULES；MODULESEX（0x100）改為
            // RTL_PROCESS_MODULE_INFORMATION_EX 串列（NextOffset、基本資訊、映像標頭的 CheckSum／TimeDateStamp／ImageBase，最後一項 NextOffset 為 0）；
            // MODULES32（0x40）在 32 位元程序與 MODULES 相同，64 位元程序沒有 WOW64 模組（空清單）。
            if(flags&0x141U){
                const bool extended=(flags&0x100U)!=0;std::uint64_t list=0;
                if(!(flags&0x101U) && !x86_){list=co_await reserve(unit);if(!list)co_return done(status_no_memory);}
                else{
                    const auto returned=scratch(4);std::uint64_t source=0;
                    for(unsigned attempt=0;attempt<4 && !source;++attempt){
                        (void)co_await service_callback::call(entry("ntdll.dll","LdrQueryProcessModuleInformation"),{0,0,returned});
                        const auto size=static_cast<std::uint32_t>(m.load(GuestAddress{returned},32));
                        const auto at=extended?scratch(size):co_await reserve(size);if(!at)co_return done(status_no_memory);
                        const auto status=static_cast<std::uint32_t>(co_await service_callback::call(entry("ntdll.dll","LdrQueryProcessModuleInformation"),{at,size,returned}));
                        if(!status)source=at;else if(status!=0xc0000004U)co_return done(status);
                    }
                    if(!source)co_return done(status_no_memory);
                    list=source;
                    if(extended){
                        const unsigned record=x86_?284U:296U,ex=x86_?300U:320U,base_at=x86_?4U:8U;
                        const auto count=static_cast<std::uint32_t>(m.load(GuestAddress{source},32));
                        list=co_await reserve(std::uint64_t{std::max<std::uint32_t>(count,1)}*ex);if(!list)co_return done(status_no_memory);
                        for(std::uint32_t i=0;i<count;++i){
                            const auto from=source+unit+i*record,to=list+i*ex;
                            std::vector<std::uint8_t> bytes(record);m.read(GuestAddress{from},bytes);m.write(GuestAddress{to+base_at},bytes);
                            m.store(GuestAddress{to},16,i+1<count?ex:0);
                            const auto image=m.load(GuestAddress{from+2*unit},bits);std::uint32_t checksum=0,stamp=0;std::uint64_t preferred=0;
                            try{
                                const auto nt=image+static_cast<std::uint32_t>(m.load(GuestAddress{image+0x3c},32)),optional=nt+0x18;
                                stamp=static_cast<std::uint32_t>(m.load(GuestAddress{nt+8},32));checksum=static_cast<std::uint32_t>(m.load(GuestAddress{optional+0x40},32));
                                preferred=m.load(GuestAddress{optional},16)==0x20bU?m.load(GuestAddress{optional+0x18},64):m.load(GuestAddress{optional+0x1c},32);
                            }catch(const MemoryFault&){}
                            m.store(GuestAddress{to+base_at+record},32,checksum);m.store(GuestAddress{to+base_at+record+4},32,stamp);
                            m.store(GuestAddress{to+base_at+record+8},bits,preferred);
                        }
                    }
                }
                m.store(field(buffer,12),bits,list);
            }
            // 回溯：沒有使用者模式堆疊追蹤資料庫（gflags +ust），RTL_PROCESS_BACKTRACES 為空。
            if(flags&2U){const auto traces=co_await reserve(x86_?16U:24U);if(!traces)co_return done(status_no_memory);m.store(field(buffer,13),bits,traces);}
            if(flags&0x21cU){if(const auto status=co_await query_heaps(flags))co_return done(status);}
            // 鎖：RTL_PROCESS_LOCKS {ULONG NumberOfLocks; RTL_PROCESS_LOCK_INFORMATION Locks[]}，列出 loader lock 與已登錄的 critical section；
            // LockCount 為 NT 舊式計數（未持有 -1，持有時為遞迴次數－1＋等待者），ContentionCount／EntryCount 取自 DebugInfo。
            const auto waiting_on=[&](std::uint64_t address){
                std::uint32_t total=0;
                for(const auto& [id,thread]:threads_.items){(void)id;const auto& wait=thread.wait;
                    if(thread.status==ThreadStatus::Waiting && (wait.kind==ThreadWaitKind::Critical || wait.kind==ThreadWaitKind::CriticalRetry ||
                        (wait.kind==ThreadWaitKind::CrtLockRetry && wait.critical)) && !wait.handles.empty() && wait.handles[0]==address)++total;}
                return total;
            };
            const auto owner_field=[&](std::uint64_t address){return GuestAddress{address+(x86_?12U:16U)};};
            if(flags&0x20U){
                struct Lock {std::uint64_t address,owner;std::int32_t count;std::uint32_t contention,entered,recursion,waiting;};
                std::vector<Lock> locks;
                {const auto loader=peb_base_.value+0x800;const auto depth=runtime_.loader_owner?runtime_.loader_depth:0U;
                 locks.push_back({loader,runtime_.loader_owner?thread_identifier(runtime_.loader_owner):0,depth?static_cast<std::int32_t>(depth-1U):-1,0,0,depth,0});}
                for(const auto& [address,section]:runtime_.critical_sections){
                    const bool held=critical_held(m,address,section);const auto recursion=held?critical_recursion(m,address,section):0U;const auto waiting=waiting_on(address);
                    std::uint32_t contention=0,entered=0;
                    if(section.debug)try{entered=static_cast<std::uint32_t>(m.load(GuestAddress{section.debug+(x86_?16U:32U)},32));
                        contention=static_cast<std::uint32_t>(m.load(GuestAddress{section.debug+(x86_?20U:36U)},32));}catch(const MemoryFault&){}
                    locks.push_back({address,held?(section.guest?m.load(owner_field(address),bits):thread_identifier(section.owner)):0,held?static_cast<std::int32_t>(recursion-1U+waiting):-1,contention,entered,recursion,waiting});
                }
                const unsigned record=x86_?36U:48U;
                const auto table=co_await reserve(unit+locks.size()*record);if(!table)co_return done(status_no_memory);
                m.store(GuestAddress{table},32,locks.size());
                // {Address, USHORT Type（0＝critical section）, USHORT CreatorBackTraceIndex, OwningThread, LockCount, ContentionCount, EntryCount,
                //  RecursionCount, NumberOfWaitingShared, NumberOfWaitingExclusive}。
                for(std::size_t i=0;i<locks.size();++i){
                    const auto at=table+unit+i*record;const auto& lock=locks[i];
                    m.store(GuestAddress{at},bits,lock.address);m.store(GuestAddress{at+2*unit},bits,lock.owner);
                    m.store(GuestAddress{at+3*unit},32,static_cast<std::uint32_t>(lock.count));m.store(GuestAddress{at+3*unit+4},32,lock.contention);
                    m.store(GuestAddress{at+3*unit+8},32,lock.entered);m.store(GuestAddress{at+3*unit+12},32,lock.recursion);
                    m.store(GuestAddress{at+3*unit+20},32,lock.waiting);
                }
                m.store(field(buffer,15),bits,table);
            }
            // 驗證器選項：Application Verifier 未啟用，RTL_PROCESS_VERIFIER_OPTIONS {SizeStruct, Option＝0}。
            if(flags&0x80U){const auto options=co_await reserve(12);if(!options)co_return done(status_no_memory);m.store(GuestAddress{options},32,12);m.store(field(buffer,18),bits,options);}
            // CS_OWNER（0x400）：CriticalSectionHandle 欄位指定的鎖目前的擁有者執行緒識別碼（未持有或未知為 0）。
            if(flags&0x400U){
                const auto address=m.load(field(buffer,20),bits);std::uint64_t owner=0;
                if(address==peb_base_.value+0x800)owner=runtime_.loader_owner?thread_identifier(runtime_.loader_owner):0;
                else if(const auto found=runtime_.critical_sections.find(address);found!=runtime_.critical_sections.end() && critical_held(m,address,found->second))
                    owner=found->second.guest?m.load(owner_field(address),bits):thread_identifier(found->second.owner);
                m.store(field(buffer,21),bits,owner);
            }
            co_return done(0);
        }catch(const MemoryFault&){co_return done(access_violation_status);}
        if(name=="RtlWalkHeap"){
            // RTL_HEAP_WALK_ENTRY：Win64 {DataAddress, DataSize@8, OverheadBytes@16(4), SegmentIndex@20(2), Flags@22(2), union@24(24)}；
            // Win32 {4, 4@4, 4@8, 2@12, 2@14, union@16(16)}。PROCESS_HEAP_ENTRY：{lpData, cbData(4), cbOverhead(1), iRegionIndex(1), wFlags(2), union}。
            const auto walk=call(1);if(!walk)co_return done(status_invalid_parameter);
            const unsigned size_at=unit,overhead_at=2*unit,segment_at=2*unit+4,flags_at=2*unit+6,union_at=2*unit+8;
            // 兩者的 union 版面相同：區域／區段為 {committed(4), uncommitted(4), 首, 尾}；區塊的第一欄為 hMem／Settable（指標寬度）。
            const unsigned union_bytes=x86_?16U:24U,entry_bytes=x86_?28U:40U,heap_union=x86_?12U:16U;
            const auto process=scratch(entry_bytes);
            const auto rtl_flags=static_cast<std::uint32_t>(m.load(GuestAddress{walk+flags_at},16));
            std::uint32_t win_flags=0;if(rtl_flags&1U)win_flags|=4U;if(rtl_flags&2U)win_flags|=1U;if(rtl_flags&0x100U)win_flags|=2U;
            m.store(GuestAddress{process},bits,m.load(GuestAddress{walk},bits));m.store(GuestAddress{process+unit},32,m.load(GuestAddress{walk+size_at},32));
            m.store(GuestAddress{process+unit+4},8,m.load(GuestAddress{walk+overhead_at},8));m.store(GuestAddress{process+unit+5},8,m.load(GuestAddress{walk+segment_at},8));
            m.store(GuestAddress{process+unit+6},16,win_flags);
            {std::vector<std::uint8_t> payload(union_bytes);m.read(GuestAddress{walk+union_at},payload);m.write(GuestAddress{process+heap_union},payload);}
            if(!co_await win32("kernel32.dll","HeapWalk",{call(0),process})){
                const auto error=last_error();co_return done(error==259U?status_no_more_entries:error==6U?status_invalid_handle:status_invalid_parameter);
            }
            const auto flags=static_cast<std::uint32_t>(m.load(GuestAddress{process+unit+6},16));
            std::uint32_t out_flags=0;if(flags&4U)out_flags|=1U;if(flags&1U)out_flags|=2U;if(flags&2U)out_flags|=0x100U;
            m.store(GuestAddress{walk},bits,m.load(GuestAddress{process},bits));m.store(GuestAddress{walk+size_at},bits,m.load(GuestAddress{process+unit},32));
            m.store(GuestAddress{walk+overhead_at},32,m.load(GuestAddress{process+unit+4},8));m.store(GuestAddress{walk+segment_at},16,m.load(GuestAddress{process+unit+5},8));
            m.store(GuestAddress{walk+flags_at},16,out_flags);
            {std::vector<std::uint8_t> payload(union_bytes);m.read(GuestAddress{process+heap_union},payload);m.write(GuestAddress{walk+union_at},payload);}
            co_return done(0);
        }
        if(name=="RtlSetSearchPathMode"){
            if(co_await win32("kernel32.dll","SetSearchPathMode",{call(0)}))co_return done(0);
            co_return done(last_error()==5U?status_access_denied:status_invalid_parameter);
        }
        if(name=="RtlCreateServiceSid" || name=="RtlDeriveCapabilitySidsFromName"){
            // UNICODE_STRING {Length, MaximumLength, Buffer@unit}；名稱以 RtlUpcaseUnicodeString 的規則轉大寫後雜湊 UTF-16LE 位元組。
            const auto text=call(0);if(!text)co_return done(status_invalid_parameter);
            const auto length=static_cast<std::size_t>(m.load(GuestAddress{text},16));const auto buffer=m.load(GuestAddress{text+unit},bits);
            if((length&1U) || (length && !buffer))co_return done(status_invalid_parameter);
            std::vector<std::uint8_t> bytes(length);
            for(std::size_t i=0;i<length/2;++i){const auto c=unicode_case_unit(static_cast<char16_t>(m.load(GuestAddress{buffer+i*2},16)),true);
                bytes[i*2]=static_cast<std::uint8_t>(c);bytes[i*2+1]=static_cast<std::uint8_t>(c>>8);}
            // SID：Revision 1、SubAuthorityCount、IdentifierAuthority（6 bytes 大端序）、SubAuthority[]（小端序 DWORD）。
            const auto write_sid=[&](std::uint64_t at,std::uint8_t authority,std::span<const std::uint32_t> leading,std::span<const std::uint8_t> hash){
                const auto count=leading.size()+hash.size()/4;
                m.store(GuestAddress{at},8,1);m.store(GuestAddress{at+1},8,count);for(unsigned i=0;i<5;++i)m.store(GuestAddress{at+2+i},8,0);m.store(GuestAddress{at+7},8,authority);
                for(std::size_t i=0;i<leading.size();++i)m.store(GuestAddress{at+8+i*4},32,leading[i]);
                for(std::size_t i=0;i<hash.size()/4;++i){std::uint32_t value=0;for(unsigned b=0;b<4;++b)value|=std::uint32_t{hash[i*4+b]}<<(b*8);
                    m.store(GuestAddress{at+8+(leading.size()+i)*4},32,value);}
            };
            if(name=="RtlCreateServiceSid"){
                const auto sid=call(1),size=call(2);if(!size)co_return done(status_invalid_parameter);
                constexpr std::uint32_t needed=8+4*6;
                if(static_cast<std::uint32_t>(m.load(GuestAddress{size},32))<needed || !sid){m.store(GuestAddress{size},32,needed);co_return done(status_buffer_too_small);}
                const auto hash=digest<20>(EVP_sha1(),bytes);if(!hash)co_return done(status_no_memory);
                const std::uint32_t service_rid[]{80};write_sid(sid,5,service_rid,*hash);m.store(GuestAddress{size},32,needed);co_return done(0);
            }
            if(!call(1) || !call(2))co_return done(status_invalid_parameter);
            const auto hash=digest<32>(EVP_sha256(),bytes);if(!hash)co_return done(status_no_memory);
            const std::uint32_t group[]{32},capability[]{3,1024};
            write_sid(call(1),5,group,*hash);write_sid(call(2),15,capability,*hash);co_return done(0);
        }
        if(name=="RtlFindMessage"){
            // ResourceIdPath {型別（訊息表 ID）, 名稱 1, 語言}；MESSAGE_RESOURCE_DATA {NumberOfBlocks, {LowId, HighId, OffsetToEntries}[]}，
            // MESSAGE_RESOURCE_ENTRY {USHORT Length, USHORT Flags, Text}，依 Length 逐項前進。
            const auto module=call(0),output=call(4);const auto table=static_cast<std::uint32_t>(call(1)),language=static_cast<std::uint32_t>(call(2)),id=static_cast<std::uint32_t>(call(3));
            if(!output)co_return done(status_invalid_parameter);
            const auto path=scratch(3*unit),data_entry=scratch(unit),address=scratch(unit),length=scratch(4);
            m.store(GuestAddress{path},bits,table);m.store(GuestAddress{path+unit},bits,1);m.store(GuestAddress{path+2*unit},bits,language);
            auto status=static_cast<std::uint32_t>(co_await service_callback::call(entry("ntdll.dll","LdrFindResource_U"),{module,path,3,data_entry}));
            if(status)co_return done(status);
            status=static_cast<std::uint32_t>(co_await service_callback::call(entry("ntdll.dll","LdrAccessResource"),{module,m.load(GuestAddress{data_entry},bits),address,length}));
            if(status)co_return done(status);
            const auto base=m.load(GuestAddress{address},bits);const auto size=static_cast<std::uint32_t>(m.load(GuestAddress{length},32));
            const auto found=message_table_entry(m,base,size,id);
            if(found){m.store(GuestAddress{output},bits,found);co_return done(0);}
            co_return done(status_message_not_found);
        }
        co_return done(status_invalid_parameter);
    });
}
}
