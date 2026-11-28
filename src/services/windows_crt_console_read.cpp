#include "x64arm/windows_services.hpp"
#include "service_callback_task.hpp"
#include <algorithm>

namespace x64arm {
std::span<const WindowsServiceDescriptor> crt_console_read_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{{"crt","_cgets",1},{"crt","_cgets_s",3},{"crt","_cgetws",1},{"crt","_cgetws_s",3}};
    return table;
}
std::optional<std::uint32_t> WindowsServices::invoke_crt_console_read(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    // 協程恢復時會重新進入本入口，所有驗證與副作用都放在協程內，只在第一次執行。
    CrtIoScope scope(*this,state,memory,0,true);
    if(!scope)return std::nullopt;
    try{return nested_continuation(state,memory,"CRT 主控台讀行",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const auto finish=[&](std::uint64_t value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
        const auto name=service.symbol;const bool wide=name.starts_with("_cgetws"),secure=name.ends_with("_s");const unsigned unit=wide?2U:1U;
        // 無效參數：errno＝EINVAL，有處理器時呼叫後回傳失敗值，沒有處理器時與其他 CRT 函式相同以 STATUS_INVALID_CRUNTIME_PARAMETER 結束。
        const auto invalid=[&](std::uint64_t failure)->service_callback::Task<std::optional<std::uint32_t>>{
            m.store(GuestAddress{runtime_.errno_cell},32,22);
            if(const auto handler=current_invalid_parameter_handler()){(void)co_await service_callback::call_value(handler,{0,0,0,0,0});co_return finish(failure);}
            co_return std::optional<std::uint32_t>{0xc0000417U};
        };
        // 參數驗證與 _RESET_STRING 依 _s 版本順序：buffer、容量，清空字串後再驗證 sizeRead。
        std::uint64_t target=0,capacity=0,size_read=0;bool bad=false;
        try{
            if(secure){
                target=call(0);capacity=call(1);size_read=call(2);
                if(!target || !capacity)bad=true;
                else {m.store(GuestAddress{target},static_cast<std::uint8_t>(unit*8),0);if(!size_read)bad=true;}
            }else if(!call(0))bad=true;
            else {
                capacity=m.load(GuestAddress{call(0)},static_cast<std::uint8_t>(unit*8));target=call(0)+2*unit;
                if(!capacity){m.store(GuestAddress{call(0)+unit},static_cast<std::uint8_t>(unit*8),0);m.store(GuestAddress{target},static_cast<std::uint8_t>(unit*8),0);co_return finish(target);}
            }
        }catch(const MemoryFault&){bad=true;}
        if(bad)co_return co_await invalid(secure?22U:0U);
        const unsigned pointer=x86_?4U:8U;
        std::vector<std::uint64_t> blocks;
        struct Release {WindowsServices& self;GuestMemory& m;GuestState& s;std::vector<std::uint64_t>& blocks;~Release(){for(const auto block:blocks)(void)self.free_heap(m,block,s);}} release{*this,m,s,blocks};
        const auto scratch=[&](std::size_t size)->std::uint64_t{const auto block=allocate_heap(m,std::max<std::size_t>(size,1));if(!block)throw std::bad_alloc{};m.fill(GuestAddress{block},0,std::max<std::size_t>(size,1));blocks.push_back(block);return block;};
        const auto api=[&](std::string_view dll,std::string_view symbol,std::vector<std::uint64_t> arguments)->service_callback::Task<std::uint64_t>{
            co_return co_await service_callback::call_value(resolve(dll,symbol).value,std::move(arguments));};
        const auto fail=[&](std::uint32_t error){m.store(GuestAddress{runtime_.errno_cell},32,error);return finish(secure?error:0);};
        // 傳統版的容量只計字元，安全版的容量包含結尾 NUL。
        const auto limit=secure?capacity-1:capacity;
        if(secure)m.store(GuestAddress{size_read},static_cast<std::uint8_t>(pointer*8),0);
        else m.store(GuestAddress{target-unit},static_cast<std::uint8_t>(unit*8),0);
        if(!limit)co_return finish(secure?0:target);
        constexpr std::u16string_view conin=u"CONIN$";const auto device=scratch(16);for(std::size_t i=0;i<conin.size();++i)m.store(GuestAddress{device+i*2},16,conin[i]);
        // CONIN$ 不是主控台時退回標準輸入的主控台 handle；兩者都不是主控台就失敗（EBADF）。
        const auto invalid_handle=x86_?UINT64_C(0xffffffff):UINT64_MAX;const auto mode=scratch(4);
        auto console=co_await api("kernel32.dll","CreateFileW",{device,0xc0000000U,3,0,3,0,0});bool opened=console && console!=invalid_handle;
        if(!opened || !static_cast<std::uint32_t>(co_await api("kernel32.dll","GetConsoleMode",{console,mode}))){
            if(opened)(void)co_await api("kernel32.dll","CloseHandle",{console});opened=false;
            console=co_await api("kernel32.dll","GetStdHandle",{static_cast<std::uint64_t>(x86_?UINT64_C(0xfffffff6):static_cast<std::uint64_t>(-10))});
            if(!console || console==invalid_handle || !static_cast<std::uint32_t>(co_await api("kernel32.dll","GetConsoleMode",{console,mode})))co_return fail(9);
        }
        const auto previous=m.load(GuestAddress{mode},32);
        const auto line_mode=previous|6U;
        const auto room=std::min<std::uint64_t>(limit,32766);
        const auto buffer=scratch(static_cast<std::size_t>(room*unit)),count=scratch(4);
        bool ok=previous==line_mode || co_await api("kernel32.dll","SetConsoleMode",{console,line_mode});
        std::vector<std::uint8_t> bytes;
        while(ok && bytes.size()/unit<limit){
            const auto request=std::min<std::uint64_t>(room,limit-bytes.size()/unit);
            ok=co_await api("kernel32.dll",wide?"ReadConsoleW":"ReadConsoleA",{console,buffer,request,count,0});
            if(!ok)break;
            const auto got=m.load(GuestAddress{count},32);
            if(got>request)throw HostCallFault("CRT 主控台讀行長度超過要求");
            auto used=got;
            const auto last=[&](){return m.load(GuestAddress{buffer+(used-1)*unit},static_cast<std::uint8_t>(unit*8));};
            if(used && last()=='\n')--used;
            if(used && last()=='\r')--used;
            const auto offset=bytes.size();
            bytes.resize(offset+static_cast<std::size_t>(used*unit));
            if(used)m.read(GuestAddress{buffer},std::span(bytes).subspan(offset));
            if(used<got || got<request)break;
        }
        if(previous!=line_mode)(void)co_await api("kernel32.dll","SetConsoleMode",{console,previous});
        if(opened)(void)co_await api("kernel32.dll","CloseHandle",{console});
        if(!ok)co_return fail(9);
        const auto got=bytes.size()/unit;
        if(got)m.write(GuestAddress{target},bytes);
        m.store(GuestAddress{target+bytes.size()},static_cast<std::uint8_t>(unit*8),0);
        if(secure){m.store(GuestAddress{size_read},static_cast<std::uint8_t>(pointer*8),got);co_return finish(0);}
        m.store(GuestAddress{target-unit},static_cast<std::uint8_t>(unit*8),got);co_return finish(target);
    });}catch(const service_callback::Suspended&){scope.operation.reset();throw;}
}
}
