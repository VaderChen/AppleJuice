#pragma once
#include "x64arm/windows_address_layout.hpp"
#include "windows_processor_features.hpp"
#include <string>
#include <string_view>

namespace x64arm::crt_search {
struct FrameOwner {std::string_view dll, prefix; unsigned bank; bool exports_frames;};
inline constexpr FrameOwner frame_owners[]{
    {"msvcr80.dll","frame0",0,true}, {"msvcr90.dll","frame1",1,true}, {"msvcr100.dll","frame2",2,true},
    {"msvcr110.dll","frame3",3,true}, {"msvcr120.dll","frame4",4,true}, {"msvcr120_app.dll","frame4",4,true},
    {"ucrtbase.dll","frame5",5,true}, {"vcruntime140.dll","frame5",5,true},
    {"msvcrt.dll","frame6",6,false}, {"msvcr70.dll","frame7",7,false}, {"msvcr71.dll","frame8",8,false}
};
struct FrameOperation {std::string_view name; unsigned arguments;};
inline constexpr FrameOperation frame_operations[]{
    {"_CreateFrameInfo",2},{"_FindAndUnlinkFrame",1},{"_IsExceptionObjectToBeDestroyed",1}
};
inline constexpr FrameOperation object_operations[]{
    {"__CxxQueryExceptionSize",0},{"__CxxDetectRethrow",1},{"__CxxRegisterExceptionObject",2},
    {"__CxxUnregisterExceptionObject",2},{"__DestructExceptionObject",2}
};
inline constexpr FrameOperation catch_operations[]{
    {"__TypeMatch",3},{"__BuildCatchObject",4},{"__BuildCatchObjectHelper",4}
};
inline constexpr FrameOperation image_base_operations[]{
    {"_GetImageBase",0},{"_GetThrowImageBase",0},{"_SetImageBase",1},{"_SetThrowImageBase",1}
};
inline bool image_base_operation(std::string_view name){
    if(!name.starts_with("_Get") && !name.starts_with("_Set"))return false;
    for(const auto& op:image_base_operations)if(op.name==name)return true;
    return false;
}
inline bool exports_image_base(const FrameOwner& owner,bool x86){
    return owner.dll=="ucrtbase.dll" || (!x86 && owner.bank<5);
}
inline const FrameOwner* frame_owner(std::string_view dll){
    for(const auto& owner:frame_owners)if(owner.dll==dll)return &owner;
    return nullptr;
}
constexpr std::string_view se_translator_integer(bool x86){
    return x86?"?_set_se_translator@@YAP6AXIPAU_EXCEPTION_POINTERS@@@ZH@Z":
               "?_set_se_translator@@YAP6AXIPEAU_EXCEPTION_POINTERS@@@ZH@Z";
}
constexpr std::string_view se_translator_pointer(bool x86){
    return x86?"?_set_se_translator@@YAP6AXIPAU_EXCEPTION_POINTERS@@@ZP6AXI0@Z@Z":
               "?_set_se_translator@@YAP6AXIPEAU_EXCEPTION_POINTERS@@@ZP6AXI0@Z@Z";
}
enum class TerminationAbi { Decorated, Integer, Getter, Modern, ModernUnexpected };
struct TerminationOperation {std::string_view name, routine; unsigned arguments; TerminationAbi abi;};
inline constexpr TerminationOperation termination_operations[]{
    {"?terminate@@YAXXZ","Terminate",0,TerminationAbi::Decorated},
    {"?unexpected@@YAXXZ","Unexpected",0,TerminationAbi::Decorated},
    {"?set_terminate@@YAP6AXXZP6AXXZ@Z","SetTerminate",1,TerminationAbi::Decorated},
    {"?set_unexpected@@YAP6AXXZP6AXXZ@Z","SetUnexpected",1,TerminationAbi::Decorated},
    {"?_inconsistency@@YAXXZ","Terminate",0,TerminationAbi::Integer},
    {"?set_terminate@@YAP6AXXZH@Z","SetTerminateInt",1,TerminationAbi::Integer},
    {"?set_unexpected@@YAP6AXXZH@Z","SetUnexpectedInt",1,TerminationAbi::Integer},
    {"_get_terminate","GetTerminate",0,TerminationAbi::Getter},
    {"_get_unexpected","GetUnexpected",0,TerminationAbi::Getter},
    {"__std_terminate","Terminate",0,TerminationAbi::Modern},
    {"terminate","Terminate",0,TerminationAbi::Modern},
    {"set_terminate","SetTerminate",1,TerminationAbi::Modern},
    {"unexpected","Unexpected",0,TerminationAbi::ModernUnexpected},
    {"set_unexpected","SetUnexpected",1,TerminationAbi::ModernUnexpected}
};
inline const TerminationOperation* termination_operation(std::string_view name){
    if(name.find("terminate")==name.npos && name.find("unexpected")==name.npos &&
       name!="?_inconsistency@@YAXXZ")return nullptr;
    for(const auto& op:termination_operations)if(op.name==name)return &op;
    return nullptr;
}
inline const FrameOwner* termination_owner(std::string_view dll){
    static constexpr FrameOwner debug{"msvcrtd.dll","frame9",9,false};
    if(dll==debug.dll)return &debug;
    if(dll=="crt")dll="ucrtbase.dll";
    return frame_owner(dll);
}
inline bool exports_termination(const FrameOwner& owner,const TerminationOperation& op){
    switch(op.abi){
        case TerminationAbi::Decorated:return owner.bank!=5;
        case TerminationAbi::Integer:return owner.bank<5;
        case TerminationAbi::Getter:return owner.bank<=6 && (owner.dll!="vcruntime140.dll" || op.name=="_get_unexpected");
        case TerminationAbi::Modern:return owner.dll=="ucrtbase.dll" || (owner.bank==5 && op.name=="__std_terminate");
        case TerminationAbi::ModernUnexpected:return owner.bank==5;
    }
    return false;
}
inline constexpr FrameOperation x86_local_unwind_operations[]{
    {"_except_handler3",4},{"_except_handler4_common",6},{"_local_unwind2",2},
    {"_seh_longjmp_unwind",1},{"__CxxLongjmpUnwind",1}
};
inline bool local_unwind_symbol(std::string_view symbol){
    for(const auto& op:x86_local_unwind_operations)if(op.name==symbol)return true;
    return false;
}
inline constexpr std::string_view nlg_names[]{
    "_NLG_Dispatch2","_NLG_Return","_NLG_Return2","__NLG_Dispatch2","__NLG_Return2"
};
inline const FrameOwner* nlg_owner(std::string_view dll){
    if(dll=="vcruntime140_1.dll")dll="vcruntime140.dll";
    const auto* owner=frame_owner(dll);
    return owner && owner->exports_frames?owner:nullptr;
}
inline bool nlg_symbol(std::string_view name){
    return name.starts_with("_NLG_") || name.starts_with("__NLG_");
}
inline std::string nlg_target(std::string_view dll,std::string_view name,bool x86){
    const auto* owner=nlg_owner(dll);
    if(!owner || (dll=="vcruntime140_1.dll" && (x86 || !name.starts_with("__"))))return {};
    const bool doubled=name.starts_with("__");
    // VC9／VC10 的匯出清單沿用 Win32 拼法。Win64 偵錯工具亦使用雙底線拼法。
    if(x86 && doubled && owner->bank!=5)return {};
    if(!x86 && !doubled && owner->bank!=1 && owner->bank!=2 && owner->bank!=5)return {};
    if(doubled)name.remove_prefix(1);
    std::string_view entry;
    if(name=="_NLG_Dispatch2")entry="NlgDispatch2";
    else if(name=="_NLG_Return2")entry="NlgReturn2";
    else if(name=="_NLG_Return" && !doubled)entry=x86?"NlgReturn":"NlgReturn2";
    else return {};
    const auto prefix=dll=="vcruntime140_1.dll"?"frameFh4":owner->prefix;
    return std::string(prefix)+std::string(entry);
}
inline constexpr FrameOperation seh_unwind_operations[]{
    {"_global_unwind2",1},{"_except_handler2",4},{"_local_unwind4",3},{"_seh_longjmp_unwind4",1}
};
inline bool seh_unwind_symbol(std::string_view name){
    for(const auto& op:seh_unwind_operations)if(name==op.name)return true;
    return false;
}
inline std::string seh_unwind_target(std::string_view dll,std::string_view name){
    const auto* owner=frame_owner(dll);
    const bool debug=dll=="msvcrtd.dll";
    if(!owner && !debug && dll!="msvcrt20.dll" && dll!="msvcrt40.dll" && dll!="crtdll.dll" && dll!="ntoskrnl.exe")return {};
    if(name=="_global_unwind2")return "frameGlobalUnwind2";
    const auto prefix=owner && owner->exports_frames?std::string(owner->prefix):std::string("frame6");
    if(name=="_except_handler2")return prefix+"Handler2";
    if(owner && owner->bank<=6){
        if(name=="_local_unwind4")return prefix+"Local4";
        if(name=="_seh_longjmp_unwind4")return prefix+"Jump4";
    }
    if(debug && name=="_seh_longjmp_unwind4")return prefix+"Jump4";
    return {};
}
inline constexpr std::string_view classic_ieee_owners[]{"crtdll.dll","msvcrt20.dll","msvcrt40.dll"};
inline constexpr bool classic_ieee_filter(std::string_view dll) {
    for(auto owner:classic_ieee_owners)if(owner==dll)return true;
    return false;
}
inline constexpr std::string_view ieee_filter_target(std::string_view dll) {
    if(classic_ieee_filter(dll))return "frameFilterIeeeClassic";
    if(dll=="msvcr90.dll")return "frameFilterIeee90";
    if(dll=="msvcr100.dll" || dll=="msvcr110.dll" || dll=="msvcr120.dll" ||
       dll=="msvcr120_app.dll" || dll=="ucrtbase.dll")return "frameFilterIeee";
    return {};
}
inline constexpr std::string_view legacy_init_owners[]{"msvcrt20.dll","msvcrt40.dll"};
struct LegacyInitDelete { std::string_view name,routine; };
inline constexpr LegacyInitDelete legacy_init_deletes[]{
    {"??_EIostream_init@@QAEPAXI@Z","trivialVectorDelete"},
    {"??_GIostream_init@@QAEPAXI@Z","trivialScalarDelete"}
};
inline std::string_view legacy_init_delete(std::string_view dll,std::string_view name){
    if(!name.starts_with("??_") || (dll!=legacy_init_owners[0] && dll!=legacy_init_owners[1]))return {};
    for(const auto& entry:legacy_init_deletes)if(entry.name==name)return entry.routine;
    return {};
}
inline std::string frame_target(std::string_view dll,std::string_view name){
    if(const auto entry=legacy_init_delete(dll,name);!entry.empty())return std::string(entry);
    if(name=="_freea" || name=="_freea_s"){
        const auto* owner=frame_owner(dll);
        return owner && owner->bank<5 ? "frameFreea" : "";
    }
    if(name=="_fpieee_flt")return std::string(ieee_filter_target(dll));
    if(dll=="vcruntime140.dll" && name=="__C_specific_handler_noexcept")return "frameCSpecificNoexcept";
    if(dll=="msvcp140.dll" && name=="?_ReportUnobservedException@details@Concurrency@@YAXXZ")return "frameInvalidArgFastFail";
    if(name=="_chkesp" && (frame_owner(dll) || dll=="msvcrtd.dll"))return "frameCheckEsp";
    if(name=="__report_gsfailure" && windows_fast_fail_available){
        const auto* owner=frame_owner(dll);
        if(owner && owner->exports_frames && owner->bank>=3)return "frameGsFastFail";
    }
    if(seh_unwind_symbol(name))return seh_unwind_target(dll,name);
    if(name=="_EH_prolog" && (frame_owner(dll) || dll=="msvcrtd.dll" || dll=="msvcrt40.dll"))
        return "frameEhProlog";
    if(const auto* op=termination_operation(name))
        if(const auto* owner=termination_owner(dll))return std::string(owner->prefix)+std::string(op->routine);
    const bool image_base=image_base_operation(name);
    const bool filter=name=="__CxxExceptionFilter" || name=="__FrameUnwindFilter" || name=="_is_exception_typeof";
    const bool catch_object=name=="__TypeMatch" || name.starts_with("__BuildCatchObject");
    if(!filter && !image_base && !catch_object && !name.starts_with("__Cxx") && !name.starts_with("__Destruct") && name!="_CreateFrameInfo" &&
       name!="_FindAndUnlinkFrame" && name!="_IsExceptionObjectToBeDestroyed")return {};
    const auto* owner=frame_owner(dll);
    if(!owner)return {};
    if(filter && (name=="__CxxExceptionFilter" || (name=="__FrameUnwindFilter" && owner->exports_frames) ||
                   (name=="_is_exception_typeof" && owner->bank==5)))return std::string(owner->prefix)+std::string(name);
    if(catch_object && owner->exports_frames)for(const auto& op:catch_operations)
        if(op.name==name)return std::string(owner->prefix)+std::string(name);
    if(image_base && exports_image_base(*owner,false))return std::string(owner->prefix)+std::string(name);
    for(const auto& op:object_operations)if(op.name==name)return std::string(owner->prefix)+std::string(name);
    if(owner->exports_frames)for(const auto& op:frame_operations)
        if(op.name==name)return std::string(owner->prefix)+std::string(name);
    return {};
}
constexpr std::uint64_t image_address(bool x86) noexcept {
    constexpr std::size_t slot=26;
    static_assert(slot<windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(x86?ExecutionMode::X86:ExecutionMode::X64,slot);
}
}
