#include "x64arm/windows_services.hpp"
#include "x64arm/unicode.hpp"
#include "crt_exit_exports.hpp"
#include "service_callback_task.hpp"
#include <bit>

namespace x64arm {
namespace {
std::string_view runtime_error(std::int32_t number) {
    switch(number) {
    case 0:return "stack overflow";
    case 1:return "null pointer assignment";
    case 2:return "floating point support not loaded";
    case 3:return "integer divide by zero";
    case 8:return "not enough space for arguments";
    case 9:return "not enough space for environment";
    case 10:return "abnormal program termination";
    case 16:return "not enough space for thread data";
    case 17:return "unexpected multithread lock error";
    case 18:return "unexpected heap error";
    case 19:return "unable to open console device";
    case 24:return "not enough space for _onexit/atexit table";
    case 25:return "pure virtual function call";
    case 26:return "not enough space for stdio initialization";
    case 27:return "not enough space for lowio initialization";
    case 28:return "unable to initialize heap";
    case 29:return "unable to initialize environment";
    case 30:return "CRT not initialized";
    case 31:return "attempt to initialize the CRT more than once";
    default:return "unrecognized C runtime error";
    }
}
}
std::span<const WindowsServiceDescriptor> crt_exit_exports::descriptors(){
    static const auto entries=[] {
        std::vector<WindowsServiceDescriptor> result;
        for(const auto& p:providers){
            const auto add=[&](std::string_view name,unsigned count){result.push_back({p.module,name,count,0,0,0,true});};
            add("_amsg_exit",1);add("_set_error_mode",1);add("_assert",3);
            add("atexit",1);add("_onexit",1);add("__dllonexit",3);
            add("exit",1);add("_exit",1);add("_cexit",0);add("_c_exit",0);
            if(p.module!="msvcrtd.dll"){add("_wassert",3);add("_crt_atexit",1);}
        }
        return result;
    }();
    return entries;
}
std::optional<std::uint32_t> WindowsServices::invoke_legacy_crt_exit(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const auto name=service.symbol;
    if(name=="_amsg_exit" || name=="_set_error_mode" || name=="_assert" || name=="_wassert")
        return invoke_crt_error(state,memory,service);
    if(name=="_exit" || name=="_c_exit" || name=="__dllonexit")
        return invoke_runtime(state,memory,{"crt",name,service.arguments});
    const auto table=legacy_crt_exit_state(state,memory,service.family);
    const WindowsCall arg(state,memory,service);
    if(name=="atexit" || name=="_crt_atexit" || name=="_onexit"){
        const auto target=arg(0);
        const bool registered=target && !runtime_.exiting &&
            nested_service(state,memory,"crt","_register_onexit_function",{table.value,target})==0;
        arg.return_to(state,name=="_onexit"?(registered?target:0):(registered?0:UINT32_MAX));
        return std::nullopt;
    }
    // 每個 CRT 用自己的表。共用執行器在每次回呼後重讀表格，可接納回呼中新登錄的函式。
    const bool terminate=name=="exit";
    const auto code=terminate?static_cast<std::uint32_t>(arg(0)):0;
    return nested_continuation(state,memory,"LegacyCrtExit",[this,service,table,terminate,code](GuestState& current,GuestMemory& mem)->service_callback::Task<std::optional<std::uint32_t>>{
        (void)co_await service_callback::call(resolve("crt","_execute_onexit_table").value,{table.value});
        (void)flush_crt_streams(mem);
        if(terminate)co_return finish_process(current,mem,code);
        WindowsCall(current,mem,service).return_to(current,0);
        co_return std::nullopt;
    });
}
std::optional<std::uint32_t> WindowsServices::invoke_crt_error(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    const WindowsCall arg(state,memory,service);
    const auto number=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(arg(0)));
    const auto owner=service.family=="crtdll.dll"?std::string_view{"msvcrt.dll"}:service.family;
    const auto mode_cell=crt_exit_exports::provider(owner)?
        legacy_crt_exit_state(state,memory,owner).value+3U*(x86_?4U:8U):0;
    const auto mode=mode_cell?static_cast<int>(memory.load(GuestAddress{mode_cell},32)):runtime_.crt_error_mode;
    if(service.symbol=="_set_error_mode") {
        if(number<0 || number>3) {
            memory.store(GuestAddress{runtime_.errno_cell},32,22);
            if(const auto handler=current_invalid_parameter_handler()) {start_callbacks(state,memory,{{handler,{0,0,0,0,0}}},Continuation::Return,UINT32_MAX);return std::nullopt;}
            return 0xc0000417U;
        }
        if(number!=3){
            if(mode_cell)memory.store(GuestAddress{mode_cell},32,static_cast<std::uint32_t>(number));
            else runtime_.crt_error_mode=number;
        }
        arg.return_to(state,static_cast<std::uint32_t>(mode));return std::nullopt;
    }
    const bool gui=mode==2 || (!mode && runtime_.app_type==2);
    if(service.symbol=="_amsg_exit"){
        return nested_continuation(state,memory,"CrtFatalMessage",[this,service,number,gui](GuestState& current,GuestMemory& mem)->service_callback::Task<std::optional<std::uint32_t>>{
            const auto message="runtime error R"+std::to_string(INT64_C(6000)+number)+"\n"+std::string(runtime_error(number))+"\n";
            if(gui){
                GuestScratch scratch(*this,mem,current);
                const auto text=utf16_bytes(utf8_to_utf16(message)),caption=utf16_bytes(u"Microsoft Visual C++ Runtime Library");
                const auto buffer=scratch.allocate(text.size()+caption.size());
                if(buffer){
                    mem.write(GuestAddress{buffer},text);mem.write(GuestAddress{buffer+text.size()},caption);
                    (void)co_await service_callback::call(resolve("user32.dll","MessageBoxW").value,{0,buffer,buffer+text.size(),0x10});
                }
            }else (void)write_standard_output(2,{reinterpret_cast<const std::uint8_t*>(message.data()),message.size()});
            const auto name=crt_exit_exports::hook(service.family,x86_);
            if(name.empty())co_return finish_process(current,mem,255);
            // 訊息框會進入客體訊息迴圈，直到通知結束才讀取可以由客體替換的終止函式。
            (void)legacy_crt_exit_state(current,mem,service.family);
            const auto target=mem.load(builtin_constant_address(service.family,name),x86_?32:64);
            (void)co_await service_callback::call(target,{255});
            WindowsCall(current,mem,service).return_to(current,0);
            co_return std::nullopt;
        });
    }
    const auto read=[&](std::uint64_t pointer){return service.symbol=="_wassert"?read_utf16(memory,GuestAddress{pointer}):cp1252_to_utf16(read_ansi(memory,pointer));};
    const auto message="Assertion failed!\nFile: "+utf16_to_utf8(read(arg(1)))+"\nLine: "+std::to_string(static_cast<std::uint32_t>(arg(2)))+"\nExpression: "+utf16_to_utf8(read(arg(0)))+"\n";
    if(gui) {
        const auto text=utf16_bytes(utf8_to_utf16(message)),caption=utf16_bytes(u"Microsoft Visual C++ Runtime Library");
        const auto base=allocate_heap(memory,text.size()+caption.size());
        if(!base)return invoke_runtime(state,memory,{"crt","abort",0});
        try{
            memory.write(GuestAddress{base},text);memory.write(GuestAddress{base+text.size()},caption);
            // 共用原生／headless 模態對話框；保留呼叫端堆疊，Ignore 可正常返回。
            const GuestCallback dialog{resolve("user32.dll","MessageBoxW").value,
                {0,base,base+text.size(),0x12U}};
            start_callbacks(state,memory,{dialog},Continuation::CrtAssertion,base);
        }catch(...){(void)free_heap(memory,base,state);throw;}
        return std::nullopt;
    }
    (void)write_standard_output(2,{reinterpret_cast<const std::uint8_t*>(message.data()),message.size()});
    return invoke_runtime(state,memory,{"crt","abort",0});
}
}
