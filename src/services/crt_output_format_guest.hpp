#pragma once
#include "crt_output_format.h"
#include "x64arm/windows_address_layout.hpp"
#include "x64arm/windows_runtime.hpp"
#include <algorithm>
#include <string_view>

namespace x64arm::crt_output_format {
inline constexpr auto image_address(bool x86) {
    constexpr std::size_t slot=36;
    static_assert(slot<windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(x86?ExecutionMode::X86:ExecutionMode::X64,slot);
}
struct Provider {std::string_view module,prefix; unsigned index;};
inline constexpr std::string_view package_owners[]{"msvcr110.dll","msvcr120.dll","msvcr120_app.dll","msvcp140.dll"};
inline constexpr std::string_view package_query="__crtIsPackagedApp";
inline constexpr char package_routine[]="crtIsPackagedApp";
inline bool has_package_query(std::string_view dll,std::string_view symbol){
    return symbol==package_query && std::find(std::begin(package_owners),std::end(package_owners),dll)!=std::end(package_owners);
}
struct PointerCheck {
    std::string_view win32,win64;
    const char* routine;
    unsigned arguments;
};
inline constexpr PointerCheck pointer_checks[]{
    {"?_ValidateRead@@YAHPBXI@Z","?_ValidateRead@@YAHPEBXI@Z","crtValidateRead",2},
    {"?_ValidateWrite@@YAHPAXI@Z","?_ValidateWrite@@YAHPEAXI@Z","crtValidateWrite",2},
    {"?_ValidateExecute@@YAHP6GHXZ@Z","?_ValidateExecute@@YAHP6A_JXZ@Z","crtValidateExecute",1}
};
inline constexpr std::string_view pointer_check_owners[]{
#define CRT_ALLOCATION_PROVIDER(tag, module, index) module,
#include "crt_allocation_providers.inc"
#undef CRT_ALLOCATION_PROVIDER
    "msvcr120_app.dll"
};
constexpr const PointerCheck* pointer_check(std::string_view dll,std::string_view symbol,bool x86) {
    if(!symbol.starts_with("?_Validate") ||
       std::ranges::find(pointer_check_owners,dll)==std::end(pointer_check_owners))return nullptr;
    for(const auto& check:pointer_checks){
        if(symbol==(x86?check.win32:check.win64))return &check;
        // VC10 x64 另保留舊拼法，函式指標仍依 Win64 ABI 傳遞。
        if(!x86 && dll=="msvcr100.dll" && check.arguments==1 && symbol==check.win32)return &check;
    }
    return nullptr;
}
inline constexpr Provider providers[]{
#define CRT_FORMAT_PROVIDER(tag, module, index) {module,#tag "_",index},
#include "crt_output_format_providers.inc"
#undef CRT_FORMAT_PROVIDER
};
inline const Provider* provider(std::string_view module) {
    if(!module.starts_with("msvcr"))return nullptr;
    for(const auto& owner:providers)if(owner.module==module)return &owner;
    return nullptr;
}
constexpr std::string_view new_handler_integer(bool x86){
    return x86?"?_set_new_handler@@YAP6AHI@ZH@Z":"?_set_new_handler@@YAP6AH_K@ZH@Z";
}
inline constexpr Provider vc7_allocators[]{
    {"msvcr70.dll","vc7_",7},{"msvcr71.dll","vc71_",8}
};
inline const Provider* allocation_provider(std::string_view module){
    static constexpr Provider debug{"msvcrtd.dll","debug_",6};
    if(module==debug.module)return &debug;
    for(const auto& p:vc7_allocators)if(module==p.module)return &p;
    const auto* owner=provider(module);
    return owner && owner->index!=0?owner:nullptr;
}
struct RetryExport { std::string_view name; unsigned arguments; };
inline constexpr RetryExport retry_exports[]{
    {"_malloc_crt",1}, {"_calloc_crt",2}, {"_realloc_crt",2}, {"_recalloc_crt",3}, {"_set_malloc_crt_max_wait",1}
};
inline const Provider* retry_provider(std::string_view module,std::string_view symbol) {
    if (!symbol.ends_with("_crt") && symbol!="_set_malloc_crt_max_wait") return nullptr;
    if (std::ranges::find(retry_exports,symbol,&RetryExport::name)==std::end(retry_exports)) return nullptr;
    const auto* owner=provider(module);
    return owner && owner->index ? owner : nullptr;
}
struct DebugNewExport {std::string_view name, operation;unsigned arguments;};
inline constexpr DebugNewExport debug_new_exports[]{
    {"?_query_new_handler@@YAP6AHI@ZXZ","_query_new_handler",0},{"?_query_new_mode@@YAHXZ","_query_new_mode",0},
    {"?_set_new_handler@@YAP6AHI@ZP6AHI@Z@Z","_set_new_handler",1},{"?_set_new_mode@@YAHH@Z","_set_new_mode",1},
    {"?set_new_handler@@YAP6AXXZP6AXXZ@Z","?set_new_handler@@YAP6AXXZP6AXXZ@Z",1},{"_callnewh","_callnewh",1},
#define CRT_DEBUG_HEAP(name,entry,arguments) {name,"debug_" #entry,arguments},
#include "crt_debug_heap_exports.inc"
#undef CRT_DEBUG_HEAP
};
inline std::string_view debug_heap_entry(std::string_view name) {
    for(const auto& entry:debug_new_exports)
        if(entry.name==name && entry.operation.starts_with("debug_"))return entry.operation;
    return {};
}
inline std::string_view debug_new_operation(std::string_view name){
    if(name.starts_with('?'))for(const auto& entry:debug_new_exports)if(entry.name==name)return entry.operation;
    return name;
}
constexpr bool allocation_service(std::string_view symbol){
    return symbol=="malloc" || symbol=="calloc" || symbol=="realloc" || symbol=="_recalloc" ||
           symbol=="_aligned_malloc" || symbol=="_aligned_offset_malloc" || symbol=="_aligned_realloc" ||
           symbol=="_aligned_offset_realloc" || symbol=="_aligned_recalloc" || symbol=="_aligned_offset_recalloc" ||
           symbol=="__getmainargs" || symbol=="__wgetmainargs";
}
constexpr bool new_handler_service(std::string_view symbol){
    return symbol=="_set_new_handler" || symbol=="_query_new_handler" || symbol=="_callnewh" ||
           symbol=="_query_new_mode" || symbol=="_set_new_mode";
}
inline GuestAddress allocation_cell(const std::map<std::uint64_t,RuntimeImage>& images,bool x86,const Provider& owner,bool mode){
    const auto base=image_address(x86);
    return GuestAddress{base+images.at(base).export_names.at(mode?"new_modes":"new_handlers")+
                        owner.index*(mode || x86?4U:8U)};
}
inline GuestAddress amblksiz_entry(const std::map<std::uint64_t,RuntimeImage>& images,bool x86,
                                   std::string_view module,std::string_view name) {
    if(name!="_amblksiz" && name!="__p__amblksiz" && name!="_get_amblksiz" && name!="_set_amblksiz")return GuestAddress{0};
    struct Owner {std::string_view module,prefix;};
    static constexpr Owner owners[]{
#define CRT_AMBLKSIZ_POINTER(tag, dll) {dll,#tag "_"},
#define CRT_AMBLKSIZ_CHECKED CRT_AMBLKSIZ_POINTER
#include "crt_amblksiz_providers.inc"
#undef CRT_AMBLKSIZ_CHECKED
#undef CRT_AMBLKSIZ_POINTER
    };
    for(const auto& owner:owners)if(owner.module==module){
        const auto image=images.find(image_address(x86));
        if(image==images.end())return GuestAddress{0};
        const auto entry=image->second.export_names.find(std::string(owner.prefix)+std::string(name));
        if(entry!=image->second.export_names.end())return GuestAddress{image->first+entry->second};
    }
    return GuestAddress{0};
}
inline GuestAddress flag_cell(const std::map<std::uint64_t,RuntimeImage>& images,bool x86,const Provider& owner){
    const auto base=image_address(x86);
    return GuestAddress{base+images.at(base).export_names.at("output_flags")+sizeof(std::uint32_t)*owner.index};
}
inline std::uint32_t load_flag(GuestMemory& memory,GuestAddress cell){
    // worker 在共用映射鎖內讀一次對齊的 DWORD；讀取與客體的原子交換使用同一份記憶體。
    const auto view=memory.native_window(cell,1);
    if(view.data && view.after>=sizeof(std::uint32_t))
        return __atomic_load_n(reinterpret_cast<const std::uint32_t*>(view.data),__ATOMIC_ACQUIRE);
    return static_cast<std::uint32_t>(memory.load(cell,32));
}
}
