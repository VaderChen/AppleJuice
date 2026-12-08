// bcrypt（ncrypt 的同名匯出轉送到這裡）的 CNG 設定：設定內容（context）中各介面的函式清單、函式的提供者順序，以及提供者註冊。
// - 存在沙箱登錄 HKLM\SYSTEM\CurrentControlSet\Control\Cryptography\Configuration\Local\<內容>\<介面八位十六進位>：Functions（REG_MULTI_SZ），
//   <函式> 子機碼的 Providers（REG_MULTI_SZ）。提供者在 ...\Cryptography\Providers\<名稱>：Aliases（REG_MULTI_SZ），UM／KM 子機碼的 Image（REG_SZ）
//   與 <介面> 子機碼的 Functions、Flags（REG_DWORD）。
// - Default 內容在登錄沒有該介面時採用內建演算法清單（與 BCryptEnumAlgorithms 共用），各函式的提供者為 Microsoft Primitive Provider；
//   第一次修改某介面時先把預設值寫入登錄再套用。其他內容須已存在於登錄。
// - 只支援 CRYPT_LOCAL；CRYPT_DOMAIN 回 STATUS_NOT_SUPPORTED。寫入前依登錄 ACL 檢查 KEY_SET_VALUE|KEY_CREATE_SUB_KEY（不足為 STATUS_ACCESS_DENIED）。
// - 加入已存在的函式或提供者時改到指定位置；CRYPT_PRIORITY_TOP（0）／CRYPT_PRIORITY_BOTTOM（0xffffffff），其他值為索引（超出時放最後）。
// - BCryptOpenAlgorithmProvider 依同一份 Default 設定：登錄中已設定的介面若不含該演算法，回 STATUS_NOT_FOUND。
#include "x64arm/windows_services.hpp"
#include "x64arm/registry_store.hpp"
#include "x64arm/windows_security_attributes.hpp"
#include "x64arm/unicode.hpp"
#include "registry_direct_write.hpp"
#include "cng_algorithms.hpp"
#include "cng_provider_buffer.hpp"
#include "cng_config_notify.hpp"
#include "cng_hash_worker.hpp"
#include <algorithm>
#include <functional>
#include <optional>
#include <set>

namespace x64arm {
namespace {
using namespace registry_direct;
constexpr std::u16string_view config_display=u"\x02\\SYSTEM\\CurrentControlSet\\Control\\Cryptography\\Configuration\\Local";
constexpr std::u16string_view providers_display=u"\x02\\SYSTEM\\CurrentControlSet\\Control\\Cryptography\\Providers";
constexpr std::uint32_t success=0,invalid_parameter=0xc000000dU,not_supported=0xc00000bbU,not_found=0xc0000225U,buffer_too_small=0xc0000023U,
    no_memory=0xc0000017U,access_denied=0xc0000022U,name_collision=0xc0000035U;
constexpr std::uint32_t crypt_local=1,crypt_domain=2,priority_bottom=0xffffffffU,crypt_overwrite=1;
constexpr std::uint32_t crypt_exclusive=1,crypt_override=0x10000;
enum class ConfigAction { Create, Delete, Configure, Query, SetProperty, QueryProperty };
struct ConfigOption { std::string_view name; ConfigAction action; bool function; };
constexpr ConfigOption config_options[]{
#define CNG_OPTION(name,args,action,function) {#name,ConfigAction::action,function},
#include "cng_context_options.inc"
#undef CNG_OPTION
};
bool same(std::u16string_view a,std::u16string_view b){return folded(a)==folded(b);}
bool valid_interface(std::uint32_t id){return (id>=1 && id<=7) || (id>=0x10001 && id<=0x10004);}
std::u16string interface_name(std::uint32_t id){
    constexpr char16_t digits[]=u"0123456789ABCDEF";std::u16string out(8,u'0');for(unsigned i=0;i<8;++i)out[7-i]=digits[(id>>(i*4))&15U];return out;
}
// 初始 Default 是內建設定。明確刪除後，重建同名內容應與其他新建內容一樣空白。
bool builtin_context(const RegistryState& registry,std::u16string_view context){
    return same(context,u"Default") && !find_value(registry,folded(config_display),u"InitialDefaultRemoved");
}
std::vector<std::u16string> default_functions(const RegistryState& registry,std::u16string_view context,std::uint32_t id){
    std::vector<std::u16string> out;if(!builtin_context(registry,context))return out;
    if(id==0x10001)return {u"KEY_STORAGE"};
    for(const auto& algorithm:cng_catalog::algorithms)if(algorithm.kind==id)out.emplace_back(algorithm.name);return out;
}
std::u16string context_display(std::u16string_view context){return std::u16string(config_display)+u"\\"+std::u16string(context);}
std::u16string interface_display(std::u16string_view context,std::uint32_t id){return context_display(context)+u"\\"+interface_name(id);}
bool context_exists(const RegistryState& registry,std::u16string_view context){return builtin_context(registry,context) || registry.keys.contains(folded(context_display(context)));}
// 介面目前的函式清單：登錄有該介面時以登錄為準，否則 Default 內容採用內建清單；兩者皆無時沒有此介面。
std::optional<std::vector<std::u16string>> read_functions(const RegistryState& registry,std::u16string_view context,std::uint32_t id){
    const auto key=folded(interface_display(context,id));
    if(registry.keys.contains(key))return multi_strings(find_value(registry,key,u"Functions"));
    auto defaults=default_functions(registry,context,id);if(defaults.empty())return std::nullopt;return defaults;
}
std::vector<std::u16string> read_providers(const RegistryState& registry,std::u16string_view context,std::uint32_t id,std::u16string_view function){
    const auto key=folded(interface_display(context,id));
    if(registry.keys.contains(key))return multi_strings(find_value(registry,key+u"\\"+folded(function),u"Providers"));
    return {id==0x10001?std::u16string(cng_config::storage_provider):std::u16string(cng_catalog::primitive_provider)};
}
std::vector<std::u16string> children(const RegistryState& registry,std::u16string_view parent){
    RegistryHandle key{};key.path=folded(parent);
    std::vector<std::u16string> names;
    for(const auto& path:registry_subkeys(registry,key)){
        const auto label=registry.display_names.find(path);
        const auto& display=label==registry.display_names.end()?path:label->second;
        names.push_back(display.substr(display.rfind(u'\\')+1));
    }
    return names;
}
void append_name(std::vector<std::u16string>& names,std::u16string_view name){
    if(!std::ranges::any_of(names,[&](const auto& item){return same(item,name);}))names.emplace_back(name);
}
#include "cng_provider_query.inc"
std::vector<std::u16string> algorithm_providers(const RegistryState& registry,std::u16string_view algorithm,bool kernel){
    std::vector<std::u16string> result;
    for(const auto& provider:registered_providers(registry)){
        const auto& image=provider.images[kernel?1:0];
        if(image && std::ranges::any_of(image->interfaces,[&](const auto& it){
            return std::ranges::any_of(it.functions,[&](const auto& fn){return same(fn,algorithm);});
        }))result.push_back(provider.name);
    }
    return result;
}
// 修改前把預設清單寫入登錄（只在該介面尚未存在於登錄時）。
void materialize(RegistryState& registry,std::u16string_view context,std::uint32_t id,std::uint64_t now){
    const auto display=interface_display(context,id);if(registry.keys.contains(folded(display)))return;
    const auto functions=default_functions(registry,context,id);put_value(registry,display,u"Functions",7,multi_string_bytes(functions),now);
    const auto owner=id==0x10001?cng_config::storage_provider:std::u16string_view(cng_catalog::primitive_provider);
    for(const auto& function:functions)put_value(registry,display+u"\\"+function,u"Providers",7,multi_string_bytes({std::u16string(owner)}),now);
}
void place(std::vector<std::u16string>& items,std::u16string_view name,std::uint32_t position){
    std::erase_if(items,[&](const auto& item){return same(item,name);});
    const auto at=position==priority_bottom?items.size():std::min<std::size_t>(position,items.size());
    items.insert(items.begin()+static_cast<std::ptrdiff_t>(at),std::u16string(name));
}
}
std::vector<std::u16string> cng_config::storage_provider_names(const RegistryState& registry){
    std::vector<std::u16string> names;
    for(const auto& provider:registered_providers(registry)){
        if(image_interface(provider.images[0],0x10001))names.push_back(provider.name);
    }
    return names;
}
bool WindowsServices::cng_function_enabled(std::u16string_view algorithm){
    // BCryptOpenAlgorithmProvider：Default 內容已在登錄設定該演算法所屬介面時，必須列在 Functions 中。
    // 結果連同登錄資料檔戳記記入 worker 快取（見 cng_hash_worker.hpp），worker 本地的 BCryptOpenAlgorithmProvider 據此判斷。
    const std::lock_guard crypto_lock(detail::crypto_state_mutex());
    const auto* entry=std::find_if(std::begin(cng_catalog::algorithms),std::end(cng_catalog::algorithms),[&](const auto& a){return same(a.name,algorithm);});
    if(entry==std::end(cng_catalog::algorithms) || (!registry_file_.empty() && !runtime_.network.external_io)){
        detail::cng_function_cache_store(algorithm,true,registry_file_,nullptr);return true;
    }
    RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);if(transaction.error)return true;
    const bool stamped=registry_store_cache_.valid && !registry_file_.empty() && registry_store_cache_.path==registry_file_;
    const auto key=folded(interface_display(u"Default",entry->kind));
    bool enabled{};
    if(!runtime_.registry.keys.contains(key))enabled=builtin_context(runtime_.registry,u"Default");
    else{
        const auto functions=multi_strings(find_value(runtime_.registry,key,u"Functions"));
        enabled=std::any_of(functions.begin(),functions.end(),[&](const auto& f){return same(f,algorithm);});
    }
    if(stamped)detail::cng_function_cache_store(algorithm,enabled,registry_file_,&registry_store_cache_.stamp);
    return enabled;
}
std::uint32_t WindowsServices::cng_configuration_call(GuestState& state,GuestMemory& memory,const WindowsCall& arg,const WindowsServiceDescriptor& service){
    const auto symbol=service.symbol;
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    if(symbol=="BCryptRegisterConfigChangeNotify"){
        if(!arg(0))return invalid_parameter;
        std::uint64_t event=0,token=0;
        try{
            memory.check(GuestAddress{arg(0)},unit,Access::Write);
            if(registry_notifications_.size()>=128)return no_memory;
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
            if(transaction.error)return access_denied;
            RegistryNotification watch;watch.filter=cng_notify::persistent;watch.context=cng_notify::revision(runtime_.registry);
            watch.snapshot=cng_notify::snapshot<decltype(watch.snapshot)>(runtime_.registry);
            WaitObject object;object.kind=WaitObject::Kind::Event;object.manual_reset=true;object.maximum=1;object.access=0x1f0003U;
            object.security_descriptor=synchronization_descriptor(memory,0).bytes;
            event=runtime_.allocate_wait_handle();watch.event=event;
            runtime_.wait_objects.emplace(event,std::move(object));
            token=next_registry_notification_++;registry_notifications_.emplace(token,std::move(watch));
            memory.store(GuestAddress{arg(0)},bits,event);return success;
        }catch(const MemoryFault&){
            if(token)registry_notifications_.erase(token);if(event)runtime_.wait_objects.erase(event);return invalid_parameter;
        }catch(const std::bad_alloc&){
            if(token)registry_notifications_.erase(token);if(event)runtime_.wait_objects.erase(event);return no_memory;
        }
    }
    if(symbol=="BCryptUnregisterConfigChangeNotify"){
        const auto handle=arg(0);
        const auto supplied=runtime_.wait_objects.find(handle);
        if(supplied==runtime_.wait_objects.end())return invalid_parameter;
        const auto watch=std::find_if(registry_notifications_.begin(),registry_notifications_.end(),[&](const auto& item){
            if(item.second.filter!=cng_notify::persistent)return false;
            const auto event=runtime_.wait_objects.find(item.second.event);
            return event!=runtime_.wait_objects.end() && cng_notify::same_event(runtime_,supplied->second,event->second);
        });
        if(watch==registry_notifications_.end())return invalid_parameter;
        auto registration=registry_notifications_.extract(watch);
        try{
            if(close_wait_object(handle))return success;
        }catch(const std::bad_alloc&){
            registry_notifications_.insert(std::move(registration));return no_memory;
        }
        registry_notifications_.insert(std::move(registration));return invalid_parameter;
    }
    const auto text=[&](std::uint64_t pointer)->std::optional<std::u16string>{if(!pointer)return std::nullopt;auto value=read_utf16(memory,GuestAddress{pointer},256);if(value.empty() || value.size()>=256)return std::nullopt;return value;};
    const auto pointer_at=[&](std::uint64_t at){return memory.load(GuestAddress{at},bits);};
    const auto accessible=[&](std::u16string probe,std::uint32_t desired){
        probe=folded(probe);
        while(!runtime_.registry.keys.contains(probe)){const auto slash=probe.find_last_of(u'\\');if(slash==probe.npos)return true;probe.resize(slash);}
        return (registry_security_access(probe,desired)&desired)==desired;
    };
    // 可寫交易內套用變更；ACL 不足、變更失敗或超出登錄上限時還原。
    const auto mutate=[&](const std::u16string& root,const std::function<std::uint32_t(RegistryState&,std::uint64_t)>& change,
                          std::uint32_t access=6U)->std::uint32_t{
        RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_);if(transaction.error)return access_denied;
        if(!accessible(root,access)){transaction.unchanged();return access_denied;}
        auto before=runtime_.registry;
        std::uint32_t status;
        try{
            const auto now=runtime_.system_filetime();
            status=change(runtime_.registry,now);
            if(!status && runtime_.registry.keys!=before.keys){
                // 發布到真實 Configuration 機碼的修改時間，同一時刻的建立／移除亦能喚醒其他程序。
                ensure_key(runtime_.registry,u"\x02\\SYSTEM\\CurrentControlSet\\Control\\Cryptography\\Configuration",now);
                const auto previous=cng_notify::revision(before);
                runtime_.registry.modified_times[cng_notify::configuration]=std::max(now,previous==UINT64_MAX?previous:previous+1);
            }
        }
        catch(...){runtime_.registry=std::move(before);transaction.unchanged();throw;}
        if(!status && (runtime_.registry.keys.size()>65536 || runtime_.registry.bytes>64U*1024U*1024U))status=no_memory;
        if(status){runtime_.registry=std::move(before);transaction.unchanged();return status;}
        if(transaction.commit()){runtime_.registry=std::move(before);return access_denied;}
        // 寫入交易仍持有檔案鎖；從已提交的本地快照通知，不另開唯讀交易。
        poll_registry_notifications(false,folded(root),5);return success;
    };
    const auto table_status=[&](std::uint32_t table)->std::uint32_t{return table==crypt_local?success:table==crypt_domain?not_supported:invalid_parameter;};
    // 共用大小查詢、呼叫者提供的緩衝區及 BCryptFreeBuffer 的單塊配置。
    const auto write_result=[&](std::size_t size,std::uint64_t size_pointer,std::uint64_t output,
                                std::optional<std::size_t> count,const auto& fill,std::uint32_t size_status=buffer_too_small)->std::uint32_t{
        if(!size_pointer || (count && !output))return invalid_parameter;
        if(size>UINT32_MAX)return no_memory;
        memory.check(GuestAddress{size_pointer},4,Access::Write);
        if(!output){memory.store(GuestAddress{size_pointer},32,size);return size_status;}
        memory.check(GuestAddress{output},unit,Access::Write);
        auto block=count?0:pointer_at(output);
        if(block && memory.load(GuestAddress{size_pointer},32)<size){
            memory.store(GuestAddress{size_pointer},32,size);return buffer_too_small;
        }
        const bool allocate=size && !block;
        if(allocate && !(block=allocate_heap(memory,size)))return no_memory;
        try{
            if(size){memory.check(GuestAddress{block},size,Access::Write);fill(block);}
            memory.store(GuestAddress{size_pointer},32,count.value_or(size));
            memory.store(GuestAddress{output},bits,block);
        }catch(...){if(allocate)(void)free_heap(memory,block,state);throw;}
        return success;
    };
    const auto write_list=[&](const std::vector<std::u16string>& names,std::uint64_t size_pointer,
                              std::uint64_t output,bool flat=false)->std::uint32_t{
        const unsigned header=flat?0U:2*unit;
        std::size_t size=header+names.size()*unit;
        for(const auto& name:names)size+=(name.size()+1)*2;
        return write_result(size,size_pointer,output,flat?std::optional{names.size()}:std::nullopt,[&](auto block){
            if(!flat){
                memory.store(GuestAddress{block},32,names.size());
                memory.store(GuestAddress{block+unit},bits,names.empty()?0:block+header);
            }
            auto at=block+header+names.size()*unit;
            for(std::size_t i=0;i<names.size();++i){
                const auto bytes=string_bytes(names[i]);
                memory.write(GuestAddress{at},bytes);
                memory.store(GuestAddress{block+header+i*unit},bits,at);at+=bytes.size();
            }
        });
    };
    const auto option=std::ranges::find(config_options,symbol,&ConfigOption::name);
    if(option!=std::end(config_options)){
        if(const auto status=table_status(u32(0)))return status;
        const auto context=text(arg(1));
        if(!context || context->find(u'\\')!=context->npos)return invalid_parameter;
        const auto action=option->action;
        const bool property=action==ConfigAction::SetProperty || action==ConfigAction::QueryProperty;
        const unsigned data_arg=option->function?4:2;
        auto display=context_display(*context);
        const auto id=option->function?u32(2):0;
        const auto function=option->function?text(arg(3)):std::nullopt;
        if(option->function){
            if(!valid_interface(id) || !function || function->find(u'\\')!=function->npos)return invalid_parameter;
            display=interface_display(*context,id)+u"\\"+*function;
        }
        const auto property_name=property?text(arg(4)):std::nullopt;
        if(property && !property_name)return invalid_parameter;
        if(property)display+=u"\\Properties";
        const auto exists=[&](const RegistryState& registry){
            if(!context_exists(registry,*context))return false;
            if(!option->function)return true;
            const auto functions=read_functions(registry,*context,id);
            return functions && std::ranges::any_of(*functions,[&](const auto& f){return same(f,*function);});
        };
        if(action==ConfigAction::Query || action==ConfigAction::QueryProperty){
            const unsigned size_arg=property?5:data_arg;
            if(!arg(size_arg))return invalid_parameter;
            std::vector<std::uint8_t> result;
            {
                RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
                if(transaction.error || !accessible(display,1))return access_denied;
                if(!exists(runtime_.registry))return not_found;
                const auto* value=find_value(runtime_.registry,folded(display),property?*property_name:u"Flags");
                if(property){
                    if(!value || value->type!=3)return not_found;
                    result=value->bytes;
                }else{
                    result.resize(8); // dwFlags、dwReserved，兩種客體 ABI 相同。
                    if(value && value->type==4 && value->bytes.size()==4)
                        std::copy_n(value->bytes.begin(),4,result.begin());
                }
            }
            return write_result(result.size(),arg(size_arg),arg(size_arg+1),std::nullopt,
                [&](auto block){memory.write(GuestAddress{block},result);});
        }
        std::vector<std::uint8_t> value;
        if(property){
            const auto length=u32(5);
            if(length && !arg(6))return invalid_parameter;
            if(length>16U*1024U*1024U)return no_memory;
            if(length){memory.check(GuestAddress{arg(6)},length,Access::Read);value.resize(length);memory.read(GuestAddress{arg(6)},value);}
        }else if(action!=ConfigAction::Delete){
            const auto config=arg(data_arg);
            if(!config && action==ConfigAction::Configure)return invalid_parameter;
            value.resize(4);
            if(config){
                const auto flags=memory.load(GuestAddress{config},32);
                if((flags&~(option->function?crypt_exclusive:crypt_exclusive|crypt_override)) ||
                   memory.load(GuestAddress{config+4},32))return invalid_parameter;
                memory.read(GuestAddress{config},value);
            }
        }
        return mutate(display,[&](RegistryState& registry,std::uint64_t now)->std::uint32_t{
            const bool present=exists(registry);
            if(action==ConfigAction::Create && present)return name_collision;
            if(action!=ConfigAction::Create && !present)return not_found;
            if(action==ConfigAction::Delete){
                if(builtin_context(registry,*context))
                    put_value(registry,std::u16string(config_display),u"InitialDefaultRemoved",4,{1,0,0,0},now);
                erase_tree(registry,folded(display));
            }else{
                if(option->function)materialize(registry,*context,id,now);
                put_value(registry,display,property?*property_name:u"Flags",property?3:4,std::move(value),now);
            }
            return success;
        },action==ConfigAction::Delete?0x10000U:6U);
    }
    if(symbol=="BCryptQueryProviderRegistration" || symbol=="BCryptResolveProviders"){
        const bool resolve=symbol=="BCryptResolveProviders";
        const unsigned output_index=resolve?6:3;
        if(!arg(output_index))return invalid_parameter;
        cng_config::ProviderBuffer result(unit,memory.limit());
        try{
            RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
            if(transaction.error || !accessible(std::u16string(providers_display),1))return access_denied;
            if(resolve){
                const auto optional_name=[&](unsigned index){
                    return arg(index)?read_utf16(memory,GuestAddress{arg(index)},256):std::u16string{};
                };
                ProviderSearch query{optional_name(0),optional_name(2),optional_name(3),u32(1),u32(4),u32(5)};
                if(query.context.empty())query.context=u"Default";
                if(query.context.size()>=256 || query.function.size()>=256 || query.provider.size()>=256 ||
                   (query.interface_id?!valid_interface(query.interface_id):query.function.empty()) ||
                   query.mode<1 || query.mode>3 || query.flags&~3U)return invalid_parameter;
                if(!context_exists(runtime_.registry,query.context))return not_found;
                if(!accessible(context_display(query.context),1))return access_denied;
                const auto refs=resolve_providers(runtime_.registry,query);
                if(refs.empty())return not_found;
                result.references(refs);
            }else{
                const auto name=text(arg(0));const auto mode=u32(1),id=u32(2);
                if(!name || mode<1 || mode>4 || (id && !valid_interface(id)))return invalid_parameter;
                auto providers=registered_providers(runtime_.registry);
                const auto owner=std::ranges::find_if(providers,[&](const auto& p){return provider_named(p,*name);});
                if(owner==providers.end() || !filter_registration(*owner,mode==4?3:mode,id))return not_found;
                result.registration(*owner);
            }
        }catch(const std::length_error&){return no_memory;}catch(const std::bad_alloc&){return no_memory;}
        return write_result(result.size(),arg(output_index),arg(output_index+1),std::nullopt,
            [&](auto block){memory.write(GuestAddress{block},result.at(block));},resolve?success:buffer_too_small);
    }
    if(symbol=="BCryptEnumProviders"){
        const auto algorithm=text(arg(0));
        if(!algorithm || !arg(1) || !arg(2) || u32(3))return invalid_parameter;
        std::vector<std::u16string> names;
        {RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
            if(transaction.error)return access_denied;
            names=algorithm_providers(runtime_.registry,*algorithm,service.family=="cng.sys");}
        if(names.empty())return not_found;
        return write_list(names,arg(1),arg(2),true);
    }
    if(symbol=="BCryptEnumContexts" || symbol=="BCryptEnumRegisteredProviders"){
        const bool contexts=symbol=="BCryptEnumContexts";
        if(contexts){if(const auto status=table_status(u32(0)))return status;}
        std::vector<std::u16string> names;
        {RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
            if(transaction.error)return access_denied;
            names=children(runtime_.registry,contexts?config_display:providers_display);
            if(contexts && builtin_context(runtime_.registry,u"Default"))append_name(names,u"Default");}
        if(!contexts){
            append_name(names,cng_catalog::primitive_provider);
            append_name(names,cng_config::storage_provider);
        }
        return write_list(names,arg(contexts?1:0),arg(contexts?2:1));
    }
    if(symbol=="BCryptEnumContextFunctions" || symbol=="BCryptEnumContextFunctionProviders"){
        if(const auto status=table_status(u32(0)))return status;
        const bool providers=symbol=="BCryptEnumContextFunctionProviders";
        const auto context=text(arg(1));
        const auto function=providers?text(arg(3)):std::nullopt;
        if(!context || !valid_interface(u32(2)) || (providers && !function))return invalid_parameter;
        std::vector<std::u16string> names;
        {RegistryTransaction transaction(runtime_.registry,registry_file_,&registry_store_cache_,true);
            if(transaction.error || !context_exists(runtime_.registry,*context))return not_found;
            auto functions=read_functions(runtime_.registry,*context,u32(2));
            if(!functions)return not_found;
            if(providers){
                if(!std::ranges::any_of(*functions,[&](const auto& f){return same(f,*function);}))return not_found;
                names=read_providers(runtime_.registry,*context,u32(2),*function);
                if(names.empty())return not_found;
            }else names=std::move(*functions);}
        return write_list(names,arg(providers?4:3),arg(providers?5:4));
    }
    if(symbol=="BCryptAddContextFunction" || symbol=="BCryptRemoveContextFunction"){
        // (dwTable, pszContext, dwInterface, pszFunction[, dwPosition])
        if(const auto status=table_status(u32(0)))return status;
        const auto context=text(arg(1)),function=text(arg(3));if(!context || !function || !valid_interface(u32(2)))return invalid_parameter;
        const bool add=symbol=="BCryptAddContextFunction";const auto id=u32(2);const auto position=add?u32(4):0U;
        return mutate(context_display(*context),[&](RegistryState& registry,std::uint64_t now)->std::uint32_t{
            if(!context_exists(registry,*context))return not_found;
            auto functions=read_functions(registry,*context,id).value_or(std::vector<std::u16string>{});
            const bool present=std::any_of(functions.begin(),functions.end(),[&](const auto& f){return same(f,*function);});
            if(!add && !present)return not_found;
            if(add && functions.size()>=1024 && !present)return no_memory;
            materialize(registry,*context,id,now);const auto display=interface_display(*context,id);
            if(add){place(functions,*function,position);ensure_key(registry,display+u"\\"+*function,now);}
            else {std::erase_if(functions,[&](const auto& f){return same(f,*function);});erase_tree(registry,folded(display+u"\\"+*function));}
            put_value(registry,display,u"Functions",7,multi_string_bytes(functions),now);return success;
        });
    }
    if(symbol=="BCryptAddContextFunctionProvider" || symbol=="BCryptRemoveContextFunctionProvider"){
        // (dwTable, pszContext, dwInterface, pszFunction, pszProvider[, dwPosition])：函式必須已在該介面。
        if(const auto status=table_status(u32(0)))return status;
        const auto context=text(arg(1)),function=text(arg(3)),provider=text(arg(4));if(!context || !function || !provider || !valid_interface(u32(2)))return invalid_parameter;
        const bool add=symbol=="BCryptAddContextFunctionProvider";const auto id=u32(2);const auto position=add?u32(5):0U;
        return mutate(context_display(*context),[&](RegistryState& registry,std::uint64_t now)->std::uint32_t{
            if(!context_exists(registry,*context))return not_found;
            const auto functions=read_functions(registry,*context,id);
            if(!functions || std::none_of(functions->begin(),functions->end(),[&](const auto& f){return same(f,*function);}))return not_found;
            auto providers=read_providers(registry,*context,id,*function);
            const bool present=std::any_of(providers.begin(),providers.end(),[&](const auto& p){return same(p,*provider);});
            if(!add && !present)return not_found;
            if(add && providers.size()>=64 && !present)return no_memory;
            materialize(registry,*context,id,now);
            if(add)place(providers,*provider,position);else std::erase_if(providers,[&](const auto& p){return same(p,*provider);});
            put_value(registry,interface_display(*context,id)+u"\\"+*function,u"Providers",7,multi_string_bytes(providers),now);return success;
        });
    }
    if(symbol=="BCryptRegisterProvider"){
        // (pszProvider, dwFlags, pReg)：CRYPT_PROVIDER_REG{cAliases, rgpszAliases, pUM, pKM}；CRYPT_IMAGE_REG{pszImage, cInterfaces, rgpInterfaces}；
        // CRYPT_INTERFACE_REG{dwInterface, dwFlags, cFunctions, rgpszFunctions}。已存在且沒有 CRYPT_OVERWRITE 時 STATUS_OBJECT_NAME_COLLISION。
        const auto name=text(arg(0));const auto flags=u32(1);if(!name || !arg(2) || (flags&~crypt_overwrite))return invalid_parameter;
        std::vector<std::u16string> aliases;std::array<std::optional<Image>,2> images;
        const auto reg=arg(2);const auto alias_count=static_cast<std::uint32_t>(memory.load(GuestAddress{reg},32));if(alias_count>64)return invalid_parameter;
        const auto alias_list=pointer_at(reg+unit);if(alias_count && !alias_list)return invalid_parameter;
        for(std::uint32_t i=0;i<alias_count;++i){const auto alias=text(pointer_at(alias_list+i*unit));if(!alias)return invalid_parameter;aliases.push_back(*alias);}
        for(unsigned which=0;which<2;++which){
            const auto image=pointer_at(reg+unit*(2+which));if(!image)continue;
            Image item;const auto path=text(pointer_at(image));if(!path)return invalid_parameter;item.path=*path;
            const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{image+unit},32));const auto list=pointer_at(image+unit*2);
            if(count>64 || (count && !list))return invalid_parameter;
            for(std::uint32_t i=0;i<count;++i){
                const auto entry=pointer_at(list+i*unit);if(!entry)return invalid_parameter;
                const auto id=static_cast<std::uint32_t>(memory.load(GuestAddress{entry},32)),entry_flags=static_cast<std::uint32_t>(memory.load(GuestAddress{entry+4},32));
                const auto functions=static_cast<std::uint32_t>(memory.load(GuestAddress{entry+8},32));const auto names=pointer_at(entry+(x86_?12U:16U));
                if(!valid_interface(id) || functions>1024 || (functions && !names))return invalid_parameter;
                std::vector<std::u16string> list_names;for(std::uint32_t f=0;f<functions;++f){const auto function=text(pointer_at(names+f*unit));if(!function)return invalid_parameter;list_names.push_back(*function);}
                item.interfaces.push_back({id,entry_flags,std::move(list_names)});
            }
            images[which]=std::move(item);
        }
        const auto display=std::u16string(providers_display)+u"\\"+*name;
        return mutate(display,[&](RegistryState& registry,std::uint64_t now)->std::uint32_t{
            const auto canonical=folded(display);const bool exists=registry.keys.contains(canonical) || same(*name,cng_catalog::primitive_provider);
            if(exists && !(flags&crypt_overwrite))return name_collision;
            erase_tree(registry,canonical);ensure_key(registry,display,now);
            if(!aliases.empty())put_value(registry,display,u"Aliases",7,multi_string_bytes(aliases),now);
            for(unsigned which=0;which<2;++which)if(images[which]){
                const auto image_display=display+(which?u"\\KM":u"\\UM");put_value(registry,image_display,u"Image",1,string_bytes(images[which]->path),now);
                for(const auto& entry:images[which]->interfaces){const auto key=image_display+u"\\"+interface_name(entry.id);
                    put_value(registry,key,u"Functions",7,multi_string_bytes(entry.functions),now);put_value(registry,key,u"Flags",4,{static_cast<std::uint8_t>(entry.flags),static_cast<std::uint8_t>(entry.flags>>8),static_cast<std::uint8_t>(entry.flags>>16),static_cast<std::uint8_t>(entry.flags>>24)},now);}
            }
            return success;
        });
    }
    if(symbol=="BCryptUnregisterProvider"){
        // 內建的 Microsoft Primitive Provider 不能移除（STATUS_ACCESS_DENIED）；只移除登錄中註冊的提供者。
        const auto name=text(arg(0));if(!name)return invalid_parameter;
        const auto display=std::u16string(providers_display)+u"\\"+*name;
        return mutate(display,[&](RegistryState& registry,std::uint64_t)->std::uint32_t{
            const auto canonical=folded(display);
            if(!registry.keys.contains(canonical))return same(*name,cng_catalog::primitive_provider)?access_denied:not_found;
            erase_tree(registry,canonical);return success;
        });
    }
    (void)state;throw HostCallFault("未知的 CNG 設定服務");
}
}
