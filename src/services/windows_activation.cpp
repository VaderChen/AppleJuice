// Win32 與 NTDLL 啟用內容共用客體清單資料及每執行緒堆疊。
#include "ansi_codepage.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/windows_paths.hpp"
#include "windows_activation_data.hpp"
#include <algorithm>
#include <exception>

namespace x64arm {
namespace {
// Win32 錯誤 → NTSTATUS（本家族會用到的部分）。
std::uint32_t activation_status(unsigned error){
    switch(error){
    case 0:return 0;case 6:return 0xc0000008U;case 8:return 0xc0000017U;case 87:return 0xc000000dU;case 122:return 0xc0000023U;
    case 126:return 0xc0000135U;case 1814:return 0xc000008bU;case 14004:return 0xc0150001U;case 14007:return 0xc0150008U;case 2:return 0xc0000034U;
    case 3:return 0xc000003aU;case 14001:return 0xc0150002U;case 14003:return 0xc0150004U;
    default:return 0xc00000bbU;
    }
}
using namespace activation;
constexpr unsigned peb_context_offset(bool x86) {return x86?0x1f8:0x2f8;}
}
std::uint64_t WindowsServices::process_activation_context(const GuestMemory& memory) const {
    if(!memory.mapped(peb_base_))return 0;
    const ContextLayout layout(x86_);
    const auto data=memory.load(GuestAddress{peb_base_.value+peb_context_offset(x86_)},layout.bits());
    if(data<layout.size())return 0;
    const auto context=data-layout.size();
    return valid_activation_context(memory,context) && activation_context_data(memory,context)==data?context:0;
}
std::uint64_t WindowsServices::current_activation_context() const {
    const auto stack=runtime_.activation_stacks.find(threads_.current);
    if(stack==runtime_.activation_stacks.end() || stack->second.empty())return 0;
    return stack->second.back().second;
}
bool WindowsServices::valid_activation_context(const GuestMemory& memory,std::uint64_t context) const {
    const auto allocation=allocations_.find(context);
    const ContextLayout layout(x86_);
    if(allocation==allocations_.end() || allocation->second<layout.size()+context_private_bytes)return false;
    return word(memory,context+allocation->second-context_private_bytes)==context_magic && word(memory,context)!=0;
}
std::uint64_t WindowsServices::activation_context_data(const GuestMemory& memory,std::uint64_t context) const {
    const ContextLayout layout(x86_);
    return memory.load(GuestAddress{context+layout.data()},layout.bits());
}
std::uint64_t WindowsServices::allocate_activation_context(GuestMemory& memory,std::uint64_t data,std::uint64_t extra,
                                                          std::uint64_t callback,std::uint64_t callback_context) {
    const ContextLayout layout(x86_);
    const auto context=allocate_heap(memory,layout.size()+extra+context_private_bytes);
    if(!context)throw SecurityDescriptorError{8};
    const auto tail=context+allocations_.at(context)-context_private_bytes;
    memory.store(GuestAddress{tail},32,context_magic);
    memory.store(GuestAddress{context},32,1);
    memory.store(GuestAddress{context+layout.data()},layout.bits(),data?data:context+layout.size());
    memory.store(GuestAddress{context+layout.callback()},layout.bits(),callback);
    memory.store(GuestAddress{context+layout.callback_context()},layout.bits(),callback_context);
    return context;
}
bool WindowsServices::retain_activation_context(GuestMemory& memory,std::uint64_t context) {
    if(!context)return true;
    if(!valid_activation_context(memory,context))return false;
    const auto references=word(memory,context);
    if(references==INT32_MAX)return false;
    memory.store(GuestAddress{context},32,references+1);
    return true;
}
void WindowsServices::activation_notification(GuestState& state,GuestMemory& memory,std::uint64_t context,unsigned kind) {
    const ContextLayout layout(x86_);
    const auto callback=memory.load(GuestAddress{context+layout.callback()},layout.bits());
    if(!callback)return;
    const auto tail=context+allocations_.at(context)-context_private_bytes;
    const auto used=kind==static_cast<unsigned>(Notification::Used);
    if(used && word(memory,tail+4))return; // 已停用這類通知，或同一回呼正重入查詢。
    if(used)memory.store(GuestAddress{tail+4},32,1);
    const auto disable=tail+8+kind;
    memory.store(GuestAddress{disable},8,0);
    try{
        (void)call_guest_nested(state,memory,callback,{kind,context,activation_context_data(memory,context),
            memory.load(GuestAddress{context+layout.callback_context()},layout.bits()),0,disable});
    }catch(...){
        if(used)memory.store(GuestAddress{tail+4},32,0);
        throw;
    }
    if(used)memory.store(GuestAddress{tail+4},32,memory.load(GuestAddress{disable},8)?2:0);
}
void WindowsServices::release_activation_context(GuestMemory& memory,GuestState& state,std::uint64_t context,bool notify) {
    if(!context || !valid_activation_context(memory,context))return;
    const auto references=word(memory,context);
    memory.store(GuestAddress{context},32,references-1);
    if(references!=1)return;
    try{
        if(notify)activation_notification(state,memory,context,static_cast<unsigned>(Notification::Destroy));
    }catch(...){
        (void)free_heap(memory,context,state);
        throw;
    }
    (void)free_heap(memory,context,state);
}
void WindowsServices::initialize_activation_stack(GuestMemory& memory,std::uint64_t teb) {
    const ContextLayout layout(x86_);
    const auto stack=teb+layout.embedded_stack(),cache=stack+layout.unit;
    memory.store(GuestAddress{teb+layout.stack_pointer()},layout.bits(),stack);
    memory.store(GuestAddress{cache},layout.bits(),cache);
    memory.store(GuestAddress{cache+layout.unit},layout.bits(),cache);
    memory.store(GuestAddress{stack+3*layout.unit},32,2); // inline stack
}
std::uint64_t WindowsServices::activation_stack_address() const {
    const auto thread=threads_.items.find(threads_.current);
    if(thread==threads_.items.end() || !thread->second.teb)return 0;
    return thread->second.teb+ContextLayout(x86_).embedded_stack();
}
void WindowsServices::trim_activation_stack(GuestMemory& memory,GuestState& state,std::size_t keep) {
    const auto found=runtime_.activation_stacks.find(threads_.current);
    if(found==runtime_.activation_stacks.end() || keep>=found->second.size())return;
    auto& frames=found->second;
    const auto first=frames.begin()+static_cast<std::ptrdiff_t>(keep);
    // 先公布先前框架。客體析構通知可以重新查詢或啟用內容，不得重複釋放已拆下的框架。
    const std::vector detached(first,frames.end());
    const auto top=keep?(frames[keep-1].first&~caller_frame_tag):0;
    if(const auto stack=activation_stack_address())
        memory.store(GuestAddress{stack},ContextLayout(x86_).bits(),top);
    frames.erase(first,frames.end());
    if(frames.empty())runtime_.activation_stacks.erase(found);
    std::exception_ptr error;
    for(auto it=detached.rbegin();it!=detached.rend();++it){
        const auto [frame,context]=*it;
        if(!(frame&caller_frame_tag))(void)free_heap(memory,frame,state);
        try{release_activation_context(memory,state,context,!error);}
        catch(...){if(!error)error=std::current_exception();}
    }
    if(error)std::rethrow_exception(error);
}
void WindowsServices::release_activation_stack(GuestMemory& memory,GuestState& state) {
    trim_activation_stack(memory,state,0);
}
std::uint64_t WindowsServices::create_activation_context(GuestMemory& memory,std::span<const std::uint8_t> data) {
    const auto context=allocate_activation_context(memory,0,data.size(),0,0);
    memory.write(GuestAddress{context+ContextLayout(x86_).size()},data);
    return context;
}
std::vector<std::uint8_t> WindowsServices::activation_manifest_resource(const GuestMemory& memory,std::uint64_t module,
                                                                      std::uint64_t name,bool wide,int language) const {
    const auto* image=module_image(module);
    if(!image)throw SecurityDescriptorError{126};
    auto entry=language<0?0:gui_resource(memory,module,name,24,wide,false,language);
    if(!entry)entry=gui_resource(memory,module,name,24,wide);
    if(!entry)throw SecurityDescriptorError{1814};
    const auto length=word(memory,entry+4);
    if(!length || length>max_manifest)throw SecurityDescriptorError{14001};
    std::vector<std::uint8_t> result(length);
    memory.read(GuestAddress{image->base+word(memory,entry)},result);
    return result;
}
void WindowsServices::initialize_process_activation_context(GuestMemory& memory) {
    if(!runtime_.image.base)return;
    try{
        std::vector<std::uint8_t> source;
        try{source=activation_manifest_resource(memory,runtime_.image.base,1,true,-1);}
        catch(const SecurityDescriptorError& error){
            if(error.code!=1814 || runtime_.image.path.empty())throw;
            source=read_manifest(filesystem_,runtime_.image.path+u".manifest");
        }
        const auto manifest=parse(source);
        auto folder=activation::directory(runtime_.image.path);
        if(folder.empty())folder=u"C:\\";
        const auto data=encode(activation::resolve(filesystem_,manifest,folder,{},x86_));
        const auto context=create_activation_context(memory,data);
        memory.store(GuestAddress{peb_base_.value+peb_context_offset(x86_)},x86_?32:64,activation_context_data(memory,context));
    }catch(const SecurityDescriptorError&){
        // 不把清單上的缺少組件誤當作已載入。顯式 CreateActCtx 回報確切錯誤。
    }
}
std::optional<std::u16string> WindowsServices::activation_module_path(const GuestMemory& memory,std::u16string_view name) const {
    if(name.find_first_of(u"\\/:")!=name.npos || kernel_image_load_)return {};
    const auto key=fold(std::u16string(name));
    const auto active=current_activation_context(),process=process_activation_context(memory);
    for(const auto context:{active,process}){
        if(!context || !valid_activation_context(memory,context) || (word(memory,context+4)&context_zombified))continue;
        const auto item=find_string(memory,activation_context_data(memory,context),dll_section,key);
        if(!item || item->data_size<28 || word(memory,item->data+12)!=1)continue;
        const auto segment=word(memory,item->data+16);
        if(!fits(item->size,segment,8))continue;
        const auto length=word(memory,item->base+segment),offset=word(memory,item->base+segment+4);
        if(!fits(item->size,offset,length) || !length || length>UINT16_MAX || (length&1))continue;
        return short_text(memory,item->base+offset,length);
    }
    return {};
}
std::span<const WindowsServiceDescriptor> activation_service_descriptors() {
    static constexpr WindowsServiceDescriptor table[]{
        {"kernel32.dll","QueryActCtxW",7},{"kernel32.dll","CreateActCtxA",1},{"kernel32.dll","CreateActCtxW",1},
        {"kernel32.dll","ActivateActCtx",2},{"kernel32.dll","DeactivateActCtx",2},
        {"kernel32.dll","GetCurrentActCtx",1},{"kernel32.dll","AddRefActCtx",1},{"kernel32.dll","ReleaseActCtx",1},{"kernel32.dll","ZombifyActCtx",1},
        {"kernel32.dll","FindActCtxSectionStringA",5},{"kernel32.dll","FindActCtxSectionStringW",5},{"kernel32.dll","FindActCtxSectionGuid",5},
        {"kernel32.dll","QueryActCtxSettingsW",7},
        {"ntdll.dll","RtlActivateActivationContext",3,0,0,0x1},{"ntdll.dll","RtlActivateActivationContextEx",4,0,0,0x1},{"ntdll.dll","RtlDeactivateActivationContext",2,0,0,0x1},
        {"ntdll.dll","RtlCreateActivationContext",6,0,0,0x5},
        {"ntdll.dll","RtlActivateActivationContextUnsafeFast",2},{"ntdll.dll","RtlDeactivateActivationContextUnsafeFast",1},
        {"ntdll.dll","RtlAddRefActivationContext",1},{"ntdll.dll","RtlReleaseActivationContext",1},{"ntdll.dll","RtlZombifyActivationContext",1},
        {"ntdll.dll","RtlGetActiveActivationContext",1},{"ntdll.dll","RtlIsActivationContextActive",1},
        {"ntdll.dll","RtlQueryInformationActivationContext",7,0,0,0x9},{"ntdll.dll","RtlQueryInformationActiveActivationContext",4,0,0,0x1},
        {"ntdll.dll","RtlFindActivationContextSectionString",5,0,0,0x5},{"ntdll.dll","RtlFindActivationContextSectionGuid",5,0,0,0x5},
        {"ntdll.dll","RtlFreeThreadActivationContextStack",0},{"ntdll.dll","RtlFreeActivationContextStack",1},
        {"ntdll.dll","RtlQueryActivationContextApplicationSettings",7,0,0,0x1}
    };return table;
}
std::optional<std::uint32_t> WindowsServices::invoke_activation(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    const auto symbol=service.symbol;
    const bool native=service.family=="ntdll.dll",fastcall=x86_ && symbol.ends_with("ActivationContextUnsafeFast");
    const ContextLayout layout(x86_);
    const auto unit=layout.unit;const auto bits=layout.bits();
    const WindowsCall arg=fastcall?WindowsCall(state,memory,0):WindowsCall(state,memory,service);
    const auto dword=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto active=current_activation_context();
    const auto push=[&](std::uint64_t context,std::uint64_t caller,std::uint64_t cookie_out)->unsigned{
        if(!caller && !cookie_out)return 87;
        if(context && (!valid_activation_context(memory,context) || (word(memory,context+4)&context_zombified)))return 6;
        const auto stack=activation_stack_address();
        if(!stack)return 6;
        memory.check(GuestAddress{stack},unit,Access::Write);
        if(cookie_out)memory.check(GuestAddress{cookie_out},unit,Access::Write);
        if(caller)memory.check(GuestAddress{caller},2*unit+4,Access::Write);
        auto& frames=runtime_.activation_stacks[threads_.current];
        if(frames.size()>=1024 || (!caller && runtime_.next_activation_cookie==(x86_?UINT32_MAX:UINT64_MAX)))return 8;
        if(caller && std::any_of(frames.begin(),frames.end(),[&](const auto& frame){
            return (frame.first&~caller_frame_tag)==caller;
        }))return 87;
        try{frames.reserve(frames.size()+1);}catch(const std::bad_alloc&){return 8;}
        const auto frame=caller?caller:allocate_heap(memory,layout.frame_cookie()+unit);
        if(!frame)return 8;
        if(!retain_activation_context(memory,context)){
            if(!caller)(void)free_heap(memory,frame,state);
            return 8;
        }
        const auto previous=frames.empty()?0:frames.back().first&~caller_frame_tag;
        memory.store(GuestAddress{frame},bits,previous);
        memory.store(GuestAddress{frame+unit},bits,context);
        memory.store(GuestAddress{frame+2*unit},32,caller?0:frame_heap_allocated);
        if(!caller){
            const auto cookie=runtime_.next_activation_cookie++;
            memory.store(GuestAddress{frame+layout.frame_cookie()},bits,cookie);
            memory.store(GuestAddress{cookie_out},bits,cookie);
        }
        // 低位元標明客體呼叫者借出的框架，離開堆疊時只釋放所持內容。
        frames.emplace_back(caller?frame|caller_frame_tag:frame,context);
        memory.store(GuestAddress{stack},bits,frame);
        return 0;
    };
    const auto deactivate=[&](std::uint32_t flags,std::uint64_t cookie)->unsigned{
        if(flags&~1U)return 87;
        const auto stack=runtime_.activation_stacks.find(threads_.current);
        if(stack==runtime_.activation_stacks.end())throw CpuFault(0xc0150010U,"Activation context cookie 不屬於目前執行緒");
        const auto& frames=stack->second;
        const auto found=std::find_if(frames.begin(),frames.end(),[&](const auto& frame){
            return !(frame.first&caller_frame_tag) &&
                memory.load(GuestAddress{frame.first+layout.frame_cookie()},bits)==cookie;
        });
        if(found==frames.end())throw CpuFault(0xc0150010U,"Activation context cookie 不在堆疊中");
        const bool top=std::next(found)==frames.end();
        if(!flags && !top)throw CpuFault(0xc015000fU,"Activation context 必須按相反次序停用");
        if(flags && top)return 87;
        trim_activation_stack(memory,state,static_cast<std::size_t>(found-frames.begin()));
        return 0;
    };
    const auto notify_live=[&](std::uint64_t context,Notification type){
        if(!memory.load(GuestAddress{context+layout.callback()},bits) || !retain_activation_context(memory,context))return;
        try{activation_notification(state,memory,context,static_cast<unsigned>(type));}
        catch(...){release_activation_context(memory,state,context,false);throw;}
        release_activation_context(memory,state,context);
    };
    // QueryActCtxW 的旗標：4 使用目前內容、8 內容為 HMODULE、16 內容為位址；ntdll 版為 1／2／4。
    const auto query=[&](std::uint32_t flags,std::uint64_t context,std::uint32_t info_class,std::uint64_t buffer,std::uint64_t size,std::uint64_t written)->unsigned{
        const auto mode=flags&0x1c;
        if((flags&~0x8000001cU) || (mode && (mode&(mode-1))) || (mode==4 && context) || (!buffer && size))return 87;
        if(mode==8 || mode==16) {
            const auto* module=module_image(context,mode==16);
            if(!context)return 87;if(!module)return 126;
            if(module->base==runtime_.image.base)context=process_activation_context(memory);
            else {
                if(gui_resource(memory,module->base,2,24,true))return 50;
                context=0; // 未含 isolation-aware RT_MANIFEST #2 的模組沒有 associated context。
            }
        } else if(mode==4)context=active;
        if(context && !valid_activation_context(memory,context))return 6;
        if(info_class!=1)return 50;
        // ACTIVATION_CONTEXT_BASIC_INFORMATION：{HANDLE hActCtx, DWORD dwFlags}。
        const auto needed=x86_?8U:16U;if(written)memory.store(GuestAddress{written},bits,needed);
        if(!buffer || size<needed)return 122;
        memory.check(GuestAddress{buffer},needed,Access::Write);
        if(!(flags&0x80000000U) && !retain_activation_context(memory,context))return 8;
        memory.fill(GuestAddress{buffer},0,needed);memory.store(GuestAddress{buffer},bits,context);
        return 0;
    };
    const auto find_section=[&](std::uint32_t flags,std::uint64_t extension,unsigned section,std::uint64_t key,
                                std::uint64_t output,bool guid)->unsigned{
        if((flags&~1U) || extension || !key || !output)return 87;
        memory.check(GuestAddress{output},4,Access::Read);
        const auto supplied=word(memory,output);
        const unsigned required=x86_?36U:64U;
        std::u16string name;
        std::array<std::uint8_t,16> identifier{};
        if(guid)memory.read(GuestAddress{key},identifier);
        else if(native){
            const auto length=static_cast<std::uint32_t>(memory.load(GuestAddress{key},16));
            const auto maximum=memory.load(GuestAddress{key+2},16);
            const auto address=memory.load(GuestAddress{key+unit},bits);
            if(length>maximum || (length&1) || (!address && length))return 87;
            name=short_text(memory,address,length);
        }else name=symbol.ends_with('A')?utf8_to_utf16(ansi_to_utf8(read_ansi(memory,key))):read_utf16(memory,GuestAddress{key});
        for(const auto context:{active,process_activation_context(memory)}){
            if(!context || !valid_activation_context(memory,context) || (word(memory,context+4)&context_zombified))continue;
            const auto blob=activation_context_data(memory,context);
            const auto data=guid?find_guid(memory,blob,section,identifier):find_string(memory,blob,section,name);
            if(!data)continue;
            if(supplied<required)return 87;
            const auto last=std::min(supplied,x86_?44U:72U);
            memory.check(GuestAddress{output},last,Access::Write);
            if((flags&1) && !retain_activation_context(memory,context))return 8;
            try{notify_live(context,Notification::Used);}
            catch(...){
                if(flags&1)release_activation_context(memory,state,context,false);
                throw;
            }
            const auto store=[&](unsigned at,unsigned width,std::uint64_t value){
                memory.store(GuestAddress{output+at},static_cast<std::uint8_t>(width),value);
            };
            store(4,32,data->version);store(8,bits,data->data);store(x86_?12:16,32,data->data_size);
            store(x86_?16:24,bits,data->global);store(x86_?20:32,32,data->global_size);
            store(x86_?24:40,bits,data->base);store(x86_?28:48,32,data->size);
            store(x86_?32:56,bits,(flags&1)?context:0);
            if(last>=(x86_?40U:68U))store(x86_?36:64,32,data->assembly);
            if(last>=(x86_?44U:72U))store(x86_?40:68,32,0);
            return 0;
        }
        return 14007;
    };
    const auto settings=[&](std::uint32_t flags,std::uint64_t context,std::uint64_t name_space,std::uint64_t setting,
                            std::uint64_t buffer,std::uint64_t size,std::uint64_t written)->unsigned{
        if(flags || !setting)return 87;
        if(context && !valid_activation_context(memory,context))return 6;
        const auto ns=name_space?read_utf16(memory,GuestAddress{name_space}):std::u16string(settings_namespace);
        if(!ns.starts_with(u"http://schemas.microsoft.com/SMI/") || !ns.ends_with(u"/WindowsSettings"))return 87;
        const auto name=read_utf16(memory,GuestAddress{setting});
        if(!context)context=active?active:process_activation_context(memory);
        if(context && valid_activation_context(memory,context) && !(word(memory,context+4)&context_zombified)){
            const auto item=find_string(memory,activation_context_data(memory,context),settings_section,name,ns);
            if(item && item->data_size>=32){
                const auto length=word(memory,item->data+24),offset=word(memory,item->data+28);
                if((length&1) || !fits(item->data_size,offset,std::uint64_t{length}+2))return 14001;
                if(written)memory.store(GuestAddress{written},bits,length/2+1);
                if(!buffer || size<length/2+1)return 122;
                std::vector<std::uint8_t> bytes(length+2);
                memory.read(GuestAddress{item->data+offset},bytes);
                memory.write(GuestAddress{buffer},bytes);
                return 0;
            }
        }
        if(written)memory.store(GuestAddress{written},bits,0);
        return 14007;
    };
    const auto get_current=[&](std::uint64_t output)->unsigned{
        if(!output)return 87;
        memory.check(GuestAddress{output},unit,Access::Write);
        if(!retain_activation_context(memory,active))return 6;
        memory.store(GuestAddress{output},bits,active);
        return 0;
    };
    const auto zombify=[&](std::uint64_t context)->unsigned{
        if(!context)return 87;
        if(!valid_activation_context(memory,context))return 6;
        const auto context_flags=word(memory,context+4);
        if(!(context_flags&context_zombified)){
            memory.store(GuestAddress{context+4},32,context_flags|context_zombified);
            notify_live(context,Notification::Zombify);
        }
        return 0;
    };
    const auto win32=[&](unsigned error,std::uint64_t success=1){if(error){last_error_=error;arg.return_to(state,0);}else arg.return_to(state,success);return std::optional<std::uint32_t>{};};
    const auto status=[&](unsigned error){arg.return_to(state,activation_status(error));return std::optional<std::uint32_t>{};};
    if(native){
        if(symbol=="RtlCreateActivationContext"){
            // Windows 接受序列化的 ACTIVATION_CONTEXT_DATA，呼叫端在存活期間保留其映射。
            const auto blob=arg(1),output=arg(5);
            if(dword(0) || !blob || !output)return status(87);
            try{
                memory.check(GuestAddress{output},unit,Access::Write);
                memory.check(GuestAddress{blob},32,Access::Read);
                if(!valid_native_data(memory,blob)){arg.return_to(state,0xc0150003U);return std::nullopt;}
                const auto context=allocate_activation_context(memory,blob,dword(2),arg(3),arg(4));
                memory.store(GuestAddress{output},bits,context);
                return status(0);
            }catch(const SecurityDescriptorError& error){return status(error.code);}
            catch(const std::bad_alloc&){return status(8);}
            catch(const MemoryFault&){arg.return_to(state,0xc0000005U);return std::nullopt;}
        }
        if(symbol.ends_with("ActivationContextUnsafeFast")){
            const auto frame=fastcall?static_cast<std::uint32_t>(state.reg(Gpr::Rcx)):arg(0);
            if(!frame || (frame&(unit-1)))throw CpuFault(activation_status(87),"無效呼叫者啟用框架");
            memory.check(GuestAddress{frame},layout.caller_frame()+2*unit+4,Access::Read);
            if(memory.load(GuestAddress{frame},bits)<layout.caller_frame()+2*unit+4 || word(memory,frame+unit)!=1)
                throw CpuFault(activation_status(87),"無效呼叫者啟用框架格式");
            const auto embedded=frame+layout.caller_frame();
            if(symbol.starts_with("RtlActivate")){
                const auto context=fastcall?static_cast<std::uint32_t>(state.reg(Gpr::Rdx)):arg(1);
                if(const auto error=push(context,embedded,0))throw CpuFault(activation_status(error),"無法啟用呼叫者框架");
                arg.return_to(state,embedded);
            }else{
                const auto stack=runtime_.activation_stacks.find(threads_.current);
                if(stack==runtime_.activation_stacks.end() || stack->second.empty() ||
                   stack->second.back().first!=(embedded|caller_frame_tag))
                    throw CpuFault(0xc0150010U,"呼叫者啟用框架不在目前執行緒堆疊頂端");
                const auto previous=memory.load(GuestAddress{embedded},bits);
                trim_activation_stack(memory,state,stack->second.size()-1);
                arg.return_to(state,previous);
            }
            return std::nullopt;
        }
        if(symbol=="RtlActivateActivationContext")return status(push(arg(1),0,arg(2)));
        if(symbol=="RtlActivateActivationContextEx"){
            // 只有目前執行緒可以改動其啟用堆疊。
            if(arg(1) && arg(1)!=(x86_?state.fs_base:state.gs_base))return status(87);
            return status(push(arg(2),0,arg(3)));
        }
        if(symbol=="RtlDeactivateActivationContext"){
            if(const auto error=deactivate(dword(0),arg(1)))throw CpuFault(activation_status(error),"RtlDeactivateActivationContext 參數錯誤");
            arg.return_to(state,0);return std::nullopt;
        }
        if(symbol=="RtlAddRefActivationContext"){(void)retain_activation_context(memory,arg(0));arg.return_to(state,0);return std::nullopt;}
        if(symbol=="RtlReleaseActivationContext"){release_activation_context(memory,state,arg(0));arg.return_to(state,0);return std::nullopt;}
        if(symbol=="RtlZombifyActivationContext")return status(zombify(arg(0)));
        if(symbol=="RtlGetActiveActivationContext")return status(get_current(arg(0)));
        if(symbol=="RtlIsActivationContextActive"){
            const auto stack=runtime_.activation_stacks.find(threads_.current);
            const bool found=stack!=runtime_.activation_stacks.end() && std::any_of(stack->second.begin(),stack->second.end(),[&](const auto& frame){return frame.second==arg(0);});
            arg.return_to(state,found?1:0);return std::nullopt;
        }
        if(symbol=="RtlQueryInformationActivationContext"){
            const auto flags=dword(0);std::uint32_t mapped=flags&0x80000000U;
            if(flags&~0x80000007U)return status(87);if(flags&1)mapped|=4;if(flags&2)mapped|=8;if(flags&4)mapped|=16;
            return status(query(mapped,arg(1),dword(3),arg(4),arg(5),arg(6)));
        }
        if(symbol=="RtlQueryInformationActiveActivationContext")return status(query(4,0,dword(0),arg(1),arg(2),arg(3)));
        if(symbol=="RtlFindActivationContextSectionString" || symbol=="RtlFindActivationContextSectionGuid")return status(find_section(dword(0),arg(1),dword(2),arg(3),arg(4),symbol.ends_with("Guid")));
        if(symbol=="RtlFreeThreadActivationContextStack"){release_activation_stack(memory,state);arg.return_to(state,0);return std::nullopt;}
        if(symbol=="RtlFreeActivationContextStack"){if(arg(0) && arg(0)==activation_stack_address())release_activation_stack(memory,state);arg.return_to(state,0);return std::nullopt;}
        if(symbol=="RtlQueryActivationContextApplicationSettings")return status(settings(dword(0),arg(1),arg(2),arg(3),arg(4),arg(5),arg(6)));
        return std::nullopt;
    }
    if(symbol=="QueryActCtxW")return win32(query(dword(0),arg(1),dword(3),arg(4),arg(5),arg(6)));
    if(symbol.starts_with("CreateActCtx")) {
        // ACTCTX：x64 {cbSize 0, dwFlags 4, lpSource 8, ..., lpResourceName 32, ..., hModule 48}（56）；x86 {0, 4, 8, ..., 20, ..., 28}（32）。
        const unsigned size=x86_?32U:56U,resource_at=x86_?20U:32U,module_at=x86_?28U:48U;
        const auto fail=[&](unsigned error){last_error_=error;arg.return_to(state,x86_?UINT32_MAX:UINT64_MAX);return std::optional<std::uint32_t>{};};
        if(!arg(0) || memory.load(GuestAddress{arg(0)},32)!=size)return fail(87);
        memory.check(GuestAddress{arg(0)},size,Access::Read);
        const auto flags=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(0)+4},32));
        const auto source=memory.load(GuestAddress{arg(0)+8},bits),resource=memory.load(GuestAddress{arg(0)+resource_at},bits),module=memory.load(GuestAddress{arg(0)+module_at},bits);
        if((flags&~0xffU) || ((flags&0x80) && !(flags&8)))return fail(87);
        const bool wide=symbol.ends_with('W');
        const auto string=[&](std::uint64_t value){
            return wide?read_utf16(memory,GuestAddress{value}):utf8_to_utf16(ansi_to_utf8(read_ansi(memory,value)));
        };
        const auto full_path=[&](std::u16string path){
            return full_windows_environment_path(std::move(path),runtime_.current_directory,runtime_.environment);
        };
        try{
            const unsigned lang=(flags&2)?static_cast<unsigned>(memory.load(GuestAddress{arg(0)+8+unit+2},16)):0U;
            const unsigned arch=(flags&1)?static_cast<unsigned>(memory.load(GuestAddress{arg(0)+8+unit},16)):(x86_?0U:9U);
            if(arch!=(x86_?0U:9U) && arch!=UINT16_MAX)return fail(87);
            if((flags&8) && !resource)return fail(87);
            std::vector<std::uint8_t> bytes;
            std::u16string path;
            if(flags&0x80){
                bytes=activation_manifest_resource(memory,module,resource,wide,(flags&2)?static_cast<int>(lang):-1);
                path=module_image(module)->path;
            }else{
                if(!source)return fail(87);
                path=full_path(string(source));
                if((flags&8) && resource>UINT16_MAX)return fail(1814);
                bytes=read_manifest(filesystem_,path,(flags&8)?std::optional{static_cast<std::uint16_t>(resource)}:std::nullopt,lang);
            }
            auto folder=activation::directory(path);
            if(folder.empty())folder=activation::directory(runtime_.image.path);
            if(folder.empty())folder=u"C:\\";
            const auto assembly=(flags&4)?memory.load(GuestAddress{arg(0)+resource_at-unit},bits):0;
            if((flags&4) && !assembly)return fail(87);
            const auto data=encode(activation::resolve(filesystem_,parse(bytes),folder,
                assembly?full_path(string(assembly)):std::u16string{},x86_));
            const auto context=create_activation_context(memory,data);
            if(flags&0x10){
                const auto previous=process_activation_context(memory);
                (void)retain_activation_context(memory,context);
                memory.store(GuestAddress{peb_base_.value+peb_context_offset(x86_)},bits,activation_context_data(memory,context));
                release_activation_context(memory,state,previous);
            }
            return win32(0,context);
        }catch(const SecurityDescriptorError& error){return fail(error.code);}
        catch(const std::invalid_argument&){return fail(193);}
        catch(const std::bad_alloc&){return fail(8);}
    }
    if(symbol=="ActivateActCtx")return win32(push(arg(0),0,arg(1)));
    if(symbol=="DeactivateActCtx")return win32(deactivate(dword(0),arg(1)));
    if(symbol=="GetCurrentActCtx")return win32(get_current(arg(0)));
    if(symbol=="AddRefActCtx"){if(!retain_activation_context(memory,arg(0)))last_error_=6;arg.return_to(state,0);return std::nullopt;}
    if(symbol=="ReleaseActCtx"){release_activation_context(memory,state,arg(0));arg.return_to(state,0);return std::nullopt;}
    if(symbol=="ZombifyActCtx")return win32(zombify(arg(0)));
    if(symbol=="QueryActCtxSettingsW")return win32(settings(dword(0),arg(1),arg(2),arg(3),arg(4),arg(5),arg(6)));
    return win32(find_section(dword(0),arg(1),dword(2),arg(3),arg(4),symbol.ends_with("Guid")));
}
}
