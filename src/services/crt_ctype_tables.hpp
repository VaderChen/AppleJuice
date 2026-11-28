#pragma once
#include "crt_ctype_tables.h"
#include "crt_random_state.h"
#include "crt_token_exports.hpp"

namespace x64arm::crt_ctype_tables {
inline bool owns(const crt_token::Provider& p) {
    return p.version!=crt_token::Version::Native && p.module!="crtdll.dll";
}
struct Query {std::string_view name;bool wide,indirect;const char* routine;};
inline constexpr Query queries[]{
    {"__p__pctype",false,false,"ctype_cell_"},{"__p__pwctype",true,false,"wctype_cell_"},
    {"__pctype_func",false,true,"ctype_value_"},{"__pwctype_func",true,true,"wctype_value_"}
};
inline const Query* query(std::string_view name) {
    for(const auto& item:queries)if(item.name==name)return &item;
    return nullptr;
}
static_assert(CRT_CTYPE_WIDE_ARRAY+257*2<=CRT_CTYPE_BOOT_CELLS);
static_assert([]{
    for(const auto& p:crt_token::providers){
        if(CRT_RANDOM_X86_OFFSET+4*(p.slot+1)>CRT_CTYPE_X86_VIEW ||
           CRT_RANDOM_X64_OFFSET+4*(p.slot+1)>CRT_CTYPE_X64_VIEW ||
           CRT_CTYPE_X86_VIEW+12*(p.slot+1)>X64ARM_MESSAGE_X86_BASE ||
           CRT_CTYPE_X64_VIEW+24*(p.slot+1)>GUEST_CRT_ERRNO_OFFSET ||
           CRT_CTYPE_BOOT_CELLS+16*(p.slot+1)>0x800)return false;
    }
    return true;
}());
}
