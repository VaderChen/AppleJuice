#pragma once
#include "concrt_resource.hpp"

namespace x64arm::concrt_helpers {
using std::string_view;
inline constexpr string_view oversubscribe="?_Oversubscribe@_Context@details@Concurrency@@SAX_N@Z";
inline bool supports_context_wrapper(string_view dll){
    return dll!="msvcr100.dll" && concrt_resource::supported(dll);
}
struct ResidentMember {
    string_view win32,win64,routine;
    bool vc10;
    bool supports(string_view dll) const {
        return vc10?concrt_resource::supported(dll):supports_context_wrapper(dll);
    }
};
inline constexpr ResidentMember inline_depth{
    "?_GetCurrentInlineDepth@_StackGuard@details@Concurrency@@CAAAIXZ",
    "?_GetCurrentInlineDepth@_StackGuard@details@Concurrency@@CAAEA_KXZ",
    "current_inline_depth",false};
inline constexpr ResidentMember resident_members[]{
    inline_depth,
#define CONCRT_PRIVATE_MEMBER(prefix,type,abi32,abi64,routine,args,vc10) \
    {prefix type "@details@Concurrency@@" abi32,prefix type "@details@Concurrency@@" abi64,#routine,vc10},
#include "concrt_private_lock_exports.inc"
#undef CONCRT_PRIVATE_MEMBER
};
inline const ResidentMember* resident_member(string_view name){
    if(name.empty() || name.front()!='?' || name.find("@details@Concurrency@@")==name.npos)return nullptr;
    for(const auto& member:resident_members)
        if(member.win32==name || member.win64==name)return &member;
    return nullptr;
}
struct Assignment {string_view win32,win64;bool move;};
#define CONCRT_SPIN_ASSIGN(yields,ref32,ref64,move) \
    {"??4?$_SpinWait@" yields "@details@Concurrency@@QAEAAV012@" ref32 "012@@Z", \
     "??4?$_SpinWait@" yields "@details@Concurrency@@QEAAAEAV012@" ref64 "012@@Z",move}
inline constexpr Assignment assignments[]{
    CONCRT_SPIN_ASSIGN("$00","ABV","AEBV",false),
    CONCRT_SPIN_ASSIGN("$0A@","ABV","AEBV",false),
    CONCRT_SPIN_ASSIGN("$00","$$QAV","$$QEAV",true),
    CONCRT_SPIN_ASSIGN("$0A@","$$QAV","$$QEAV",true)
};
#undef CONCRT_SPIN_ASSIGN
inline const Assignment* assignment(string_view name){
    if(name.starts_with("??4?$_SpinWait@"))
        for(const auto& entry:assignments)if(entry.win32==name || entry.win64==name)return &entry;
    return nullptr;
}
inline constexpr string_view yield="?_UnderlyingYield@details@Concurrency@@YAXXZ";
inline constexpr string_view reverse_table="?_Byte_reverse_table@details@Concurrency@@3QBEB";
inline constexpr string_view table_providers[]{"msvcp110.dll","msvcp120.dll","msvcp120_app.dll","concrt140.dll"};
inline bool supplies_table(string_view dll){
    for(const auto provider:table_providers)if(provider==dll)return true;
    return false;
}
}
