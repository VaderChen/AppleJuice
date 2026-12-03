#pragma once
#include <string_view>

namespace x64arm::wow64_work_list {
enum class Operation {None, PopFree, PushFree, PushWork, TakeWork, Flush};

struct Entry {std::string_view symbol; unsigned arguments; Operation operation;};
inline constexpr Entry entries[]{
    {"RtlWow64PopCrossProcessWorkFromFreeList",1,Operation::PopFree},
    {"RtlWow64PushCrossProcessWorkOntoFreeList",2,Operation::PushFree},
    {"RtlWow64PushCrossProcessWorkOntoWorkList",3,Operation::PushWork},
    {"RtlWow64PopAllCrossProcessWorkFromWorkList",2,Operation::TakeWork},
    {"RtlWow64RequestCrossProcessHeavyFlush",1,Operation::Flush}
};
constexpr Operation operation(std::string_view name){
    if(name.starts_with("RtlWow64"))
        for(const auto& entry:entries)if(entry.symbol==name)return entry.operation;
    return Operation::None;
}
constexpr bool win64_routine(std::string_view name){
    return name=="RtlWow64GetCpuAreaInfo" || name=="RtlWow64GetCurrentCpuArea" || operation(name)!=Operation::None;
}
}
