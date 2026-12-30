// kernelbase 補充（由 kernel32 承接），沿用既有記憶體服務與 API Set 對應表：
// - VirtualAllocFromApp：與 VirtualAlloc 相同，但依文件不建立可執行頁（PAGE_EXECUTE* 為 ERROR_INVALID_PARAMETER）。
// - VirtualProtectFromApp：與 VirtualProtect 相同，但不允許同時可寫可執行（PAGE_EXECUTE_READWRITE／WRITECOPY）。
// - IsApiSetImplemented：契約名稱（可省略 .dll）經同一張 API Set 對應表解析到已實作的內建模組時為 TRUE。
// - StrCpyNXA／W：最多複製 cchMax-1 個碼元並補 NUL，回傳目的字串結尾 NUL 的位置。
// - EnumPageFilesA／W（psapi 與 K32 名稱）：宿主置換空間視為單一分頁檔 C:\pagefile.sys，ENUM_PAGE_FILE_INFORMATION 以頁為單位；
//   沒有置換空間時不呼叫回呼並回傳 TRUE。回呼傳回 FALSE 即停止。
#include "x64arm/windows_services.hpp"
#include "x64arm/windows_api_sets.hpp"
#include "x64arm/system_performance.hpp"
#include "x64arm/unicode.hpp"
#include "file_read_prefetch.hpp"
#include "monotonic_clock.hpp"
#include "service_callback_task.hpp"
#include <algorithm>
#include <atomic>

namespace x64arm::detail {void keep_request_thread(GuestThread& thread,std::uint64_t now);}
namespace x64arm {
namespace {
bool valid_api_query_name(std::string_view name){
    if(!name.ends_with(".dll"))return false;
    name.remove_suffix(4);
    if(!windows_api_set_name(name))return false;
    name.remove_prefix(4);
    const auto group=name.find('~');
    const auto label=[](std::string_view part,bool grouped){
        if(part.empty() || part.front()=='-' || part.back()=='-' || part.find("--")!=part.npos)return false;
        return std::all_of(part.begin(),part.end(),[grouped](char c){
            return (c>='a' && c<='z') || (c>='0' && c<='9') || c=='-' || (grouped && c=='_');
        });
    };
    if(group!=name.npos && !label(name.substr(group+1),true))return false;
    const auto base=name.substr(0,group);
    if(!label(base,false))return false;
    const auto level=base.rfind("-l");
    if(level==base.npos || level+2==base.size() || base[level+2]<'0' || base[level+2]>'9')return true;
    auto version=base.substr(level+2);
    for(unsigned field=0;field<3;++field){
        const auto end=version.find('-');
        const auto digits=version.substr(0,end);
        if(digits.empty() || !std::all_of(digits.begin(),digits.end(),[](char c){return c>='0' && c<='9';}))return false;
        if(end==version.npos)return field==2;
        version.remove_prefix(end+1);
    }
    return false;
}
}
std::span<const WindowsServiceDescriptor> kernelbase_extra_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"kernel32.dll","VirtualAllocFromApp",4,0,0,0xc},{"kernel32.dll","VirtualProtectFromApp",4,0,0,0x4},
        {"kernel32.dll","IsApiSetImplemented",1},{"kernel32.dll","GetApiSetModuleBaseName",4},
        {"kernel32.dll","StrCpyNXA",3,0,0,0x4},{"kernel32.dll","StrCpyNXW",3,0,0,0x4},
        {"kernel32.dll","QueryIoRingCapabilities",1},{"kernel32.dll","IsIoRingOpSupported",2},{"kernel32.dll","CreateIoRing",5,0x2},{"kernel32.dll","GetIoRingInfo",2},
        {"kernel32.dll","SubmitIoRing",4},{"kernel32.dll","CloseIoRing",1},{"kernel32.dll","PopIoRingCompletion",2},{"kernel32.dll","SetIoRingCompletionEvent",2},
        // x86 以值傳遞的 IORING_HANDLE_REF 佔 2 格、IORING_BUFFER_REF 佔 3 格、UINT64 佔 2 格：wide 位元補足清除格數，引數於實作中自堆疊解析。
        {"kernel32.dll","BuildIoRingCancelRequest",4,0x2},{"kernel32.dll","BuildIoRingReadFile",7,0x1e},{"kernel32.dll","BuildIoRingWriteFile",8,0x1e},
        {"kernel32.dll","BuildIoRingFlushFile",5,0x2},{"kernel32.dll","BuildIoRingRegisterFileHandles",4},{"kernel32.dll","BuildIoRingRegisterBuffers",4},
        {"psapi.dll","EnumPageFilesA",2},{"psapi.dll","EnumPageFilesW",2},{"kernel32.dll","K32EnumPageFilesA",2},{"kernel32.dll","K32EnumPageFilesW",2}};
    return table;
}
std::optional<std::uint32_t> WindowsServices::invoke_kernelbase_extras(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
#include "windows_ioring.inc"
    if(service.symbol.find("EnumPageFiles")!=std::string_view::npos)
        return nested_continuation(state,memory,"分頁檔列舉",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const bool wide=service.symbol.ends_with('W');
            const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
            if(!call(0)){last_error_=87;co_return finish(0);}
            const auto snapshot=native_system_performance();if(snapshot.error){last_error_=snapshot.error;co_return finish(0);}
            if(!snapshot.swap_total_pages)co_return finish(1);
            static std::atomic<std::uint64_t> peak{0};
            auto previous=peak.load();while(previous<snapshot.swap_used_pages && !peak.compare_exchange_weak(previous,snapshot.swap_used_pages)){}
            const unsigned unit=x86_?4U:8U,size=8U+3U*unit;
            const std::u16string path=u"C:\\pagefile.sys";
            std::vector<std::uint8_t> name;if(wide)name=utf16_bytes(path);else {const auto text=utf16_to_utf8(path);name.assign(text.begin(),text.end());name.push_back(0);}
            const auto block=allocate_heap(m,size+name.size());if(!block){last_error_=8;co_return finish(0);}
            struct Release {WindowsServices& self;GuestMemory& memory;GuestState& state;std::uint64_t block;~Release(){(void)self.free_heap(memory,block,state);}} release{*this,m,s,block};
            m.fill(GuestAddress{block},0,size);m.store(GuestAddress{block},32,size);
            m.store(GuestAddress{block+8},static_cast<std::uint8_t>(unit*8),snapshot.swap_total_pages);m.store(GuestAddress{block+8+unit},static_cast<std::uint8_t>(unit*8),snapshot.swap_used_pages);
            m.store(GuestAddress{block+8+2*unit},static_cast<std::uint8_t>(unit*8),std::max(peak.load(),snapshot.swap_used_pages));
            m.write(GuestAddress{block+size},name);
            (void)co_await service_callback::call(call(0),{call(1),block,block+size});
            co_return finish(1);
        });
    const WindowsCall arg(state,memory,service);const auto name=service.symbol;std::uint64_t result=0;
    const auto api=[&](std::string_view dll,std::string_view symbol,std::initializer_list<std::uint64_t> arguments){return nested_service(state,memory,dll,symbol,arguments);};
    if(name.starts_with("StrCpyNX")){
        const unsigned unit=name.ends_with('W')?2U:1U;
        const auto bits=static_cast<std::uint8_t>(unit*8);
        auto dst=arg(0),src=arg(1);
        auto remaining=static_cast<std::int32_t>(arg(2));
        if(dst && src && remaining>0){
            while(--remaining){
                const auto ch=memory.load(GuestAddress{src},bits);
                if(!ch)break;
                memory.store(GuestAddress{dst},bits,ch);
                dst+=unit;src+=unit;
            }
            memory.store(GuestAddress{dst},bits,0);
        }
        arg.return_to(state,dst);return std::nullopt;
    }
    try {
        if(name=="VirtualAllocFromApp"){
            if(static_cast<std::uint32_t>(arg(3))&0xf0U){last_error_=87;result=0;}
            else result=api("kernel32.dll","VirtualAlloc",{arg(0),arg(1),arg(2),arg(3)});
        }else if(name=="VirtualProtectFromApp"){
            if(static_cast<std::uint32_t>(arg(2))&0xc0U){last_error_=87;result=0;}
            else result=api("kernel32.dll","VirtualProtect",{arg(0),arg(1),arg(2),arg(3)});
        }else if(name=="IsApiSetImplemented" || name=="GetApiSetModuleBaseName"){
            const bool query=name=="GetApiSetModuleBaseName";
            std::string contract;
            if(arg(0)){
                try {contract=read_ansi(memory,arg(0),query?32767:256);}
                catch(const HostCallFault&){contract.clear();}
                for(auto& c:contract)if(c>='A' && c<='Z')c=static_cast<char>(c+32);
                if(!contract.ends_with(".dll"))contract+=".dll";
            }
            const auto* entry=windows_api_set_contract(contract);
            if(!query)result=entry && builtin_module(contract);
            else{
                const auto capacity=static_cast<std::uint32_t>(arg(1));
                const auto output=arg(2),length=arg(3);
                if(output && capacity)memory.store(GuestAddress{output},16,0);
                const auto host=entry?windows_api_set_provider(*entry):std::string_view{};
                if(!entry && !valid_api_query_name(contract))result=0xd000000dU;
                else if(host.empty())result=0x800710d8U;
                else{
                    const auto required=static_cast<std::uint32_t>(host.size()+1);
                    if(capacity<required || capacity>32767){
                        if(length)memory.store(GuestAddress{length},32,required);
                        result=0x8007007aU;
                    }else if(!output)result=0x80004003U;
                    else{
                        memory.check(GuestAddress{output},2U*required,Access::Write);
                        if(length)memory.store(GuestAddress{length},32,required);
                        memory.write(GuestAddress{output},utf16_bytes(std::u16string(host.begin(),host.end())));
                    }
                }
            }
        }
    }catch(const MemoryFault&){
        if(name=="GetApiSetModuleBaseName")result=0x80004003U;
        else{last_error_=998;result=0;}
    }
    arg.return_to(state,result);return std::nullopt;
}
}
