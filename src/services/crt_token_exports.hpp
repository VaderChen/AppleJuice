#pragma once
#include "crt_token_scan.h"
#include "guest_crt_state.h"
#include "guest_heap_cache_layout.h"
#include "message_metadata_layout.h"
#include "crt_error_text.h"
#include <string>
#include <string_view>

namespace x64arm::crt_token {
enum class Version {Legacy,Secure,Iso,Native};
struct Provider {std::string_view module;unsigned slot;Version version;};
inline constexpr Provider providers[]{
#define CRT_TOKEN_PROVIDER(dll,slot,version) {dll,slot,Version::version},
#include "crt_token_profiles.inc"
#undef CRT_TOKEN_PROVIDER
};
struct Entry {std::string_view name;CrtTokenKind kind;bool secure,localized;};
inline constexpr Entry entries[]{
    {"strtok",CrtTokenByte,false,false},{"wcstok",CrtTokenWide,false,false},
    {"strtok_s",CrtTokenByte,true,false},{"wcstok_s",CrtTokenWide,true,false},
    {"_mbstok",CrtTokenMbc,false,false},{"_mbstok_l",CrtTokenMbc,false,true},
    {"_mbstok_s",CrtTokenMbc,true,false},{"_mbstok_s_l",CrtTokenMbc,true,true}
};
inline const Entry* entry(std::string_view symbol){
    for(const auto& e:entries)if(e.name==symbol)return &e;
    return nullptr;
}
inline const Provider* provider(std::string_view dll){
    for(const auto& p:providers)if(p.module==dll)return &p;
    return nullptr;
}
inline bool supports(Version v,const Entry& e){
    if(v==Version::Native)return e.kind!=CrtTokenMbc && (e.secure || e.kind==CrtTokenWide);
    return v!=Version::Legacy || (!e.secure && !e.localized);
}
inline bool has_context(Version v,const Entry& e){
    return e.secure || (v==Version::Iso && e.name=="wcstok");
}
inline std::string routine(const Provider& p,const Entry& e){
    if(e.secure)return e.kind==CrtTokenByte?"guest_token_as":e.kind==CrtTokenWide?"guest_token_ws":e.localized?"guest_token_msl":"guest_token_ms";
    return "guest_token_"+std::to_string(p.slot)+(e.kind==CrtTokenByte?"a":e.kind==CrtTokenWide?"w":e.localized?"ml":"m");
}
static_assert(CRT_TOKEN_X86_OFFSET>=GUEST_CRT_X86_ERRNO_PTR+4);
static_assert(CRT_TOKEN_X64_OFFSET>=X64ARM_GUEST_HEAP_CACHE_COUNT_OFFSET+4*X64ARM_GUEST_HEAP_CACHE_CLASSES);
static_assert(CRT_ERROR_X86_OFFSET+4*CRT_ERROR_CAPACITY<=X64ARM_MESSAGE_X86_BASE);
static_assert(CRT_ERROR_X64_OFFSET+3*CRT_ERROR_CAPACITY<=GUEST_CRT_ERRNO_OFFSET);
static_assert([]{
    for(const auto& p:providers){
        if(crt_token_offset(4,p.slot,CrtTokenMbc)+4>CRT_ERROR_X86_OFFSET ||
           crt_token_offset(8,p.slot,CrtTokenMbc)+8>CRT_ERROR_X64_OFFSET)return false;
    }
    return true;
}());
}
