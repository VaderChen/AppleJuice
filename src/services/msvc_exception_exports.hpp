#pragma once

#include "x64arm/windows_runtime.hpp"
#include <algorithm>
#include <span>
#include <string_view>

namespace x64arm::detail {
inline constexpr std::string_view thread_lock_throw="?_Throw_lock_error@threads@stdext@@YAXXZ";
inline constexpr std::string_view thread_resource_throw="?_Throw_resource_error@threads@stdext@@YAXXZ";
inline constexpr bool thread_exception_throw(std::string_view symbol){
    return symbol==thread_lock_throw || symbol==thread_resource_throw;
}

enum class MsvcExceptionOperation {
    Default, DefaultClosure, BorrowMessage, IndirectMessage, Message, Copy,
    StringMessage, Assign, What, StringWhat, Destroy, ScalarDelete, VectorDelete, Raise, Vtable,
};

struct MsvcExceptionExport {
    std::string_view library, name;
    MsvcExceptionKind type;
    MsvcExceptionOperation operation;
    unsigned parameters, architectures;
    bool thiscall;

    bool supports(bool x86)const{return (architectures&(x86?1U:2U))!=0;}
};

inline constexpr MsvcExceptionExport msvc_exception_exports[]{
#define MSVC_EXCEPTION_EXPORT(library,name,type,op,params,arch,thiscall) \
    {library,name,MsvcExceptionKind::type,MsvcExceptionOperation::op,params,arch,thiscall},
#include "msvc_exception_exports.inc"
#undef MSVC_EXCEPTION_EXPORT
};

inline std::span<const MsvcExceptionExport> msvc_exception_bindings(std::string_view library,std::string_view symbol){
    if((!library.starts_with("msvcr") && library!="msvcp60.dll") || !symbol.starts_with('?'))return {};
    const auto range=std::ranges::equal_range(msvc_exception_exports,std::pair{library,symbol},{},
        [](const auto& entry){return std::pair{entry.library,entry.name};});
    return {range.begin(),range.end()};
}

inline const MsvcExceptionExport* find_msvc_exception_export(std::string_view library,std::string_view symbol,bool x86){
    for(const auto& entry:msvc_exception_bindings(library,symbol))if(entry.supports(x86))return &entry;
    return nullptr;
}
}
