#pragma once
#include "kernel_identity_layout.h"
#include <array>
#include <string_view>

namespace x64arm::kernel_identity {
enum class Kind {Word, Pointer, Quad, Address, OwnerWord};
struct Field {std::string_view name; Kind kind; unsigned offset;};
inline constexpr std::array fields{
#define KI_FIELD(name, kind, offset) Field{#name,Kind::kind,offset},
#include "kernel_identity_fields.inc"
#undef KI_FIELD
};
inline constexpr bool current(std::string_view name) {
    return name == "KeGetCurrentThread" || name == "IoGetCurrentProcess" ||
           name == "PsGetCurrentThreadId" || name == "PsGetCurrentProcessId" ||
           name == "PsGetCurrentProcessSessionId";
}
inline constexpr bool requestor(std::string_view name) {
    return name=="IoGetRequestorProcess" || name=="IoGetRequestorProcessId" || name=="IoGetRequestorSessionId";
}
inline constexpr const Field* field(std::string_view name) {
    for (const auto& item : fields) if (item.name == name) return &item;
    return nullptr;
}
inline constexpr bool routine(std::string_view name) {return current(name) || requestor(name) || field(name);}
}
