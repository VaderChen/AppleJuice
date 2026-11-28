#pragma once
#include "crt_locale_exports.hpp"
#include "crt_lowio_abi.hpp"
#include "crt_exit_exports.hpp"
#include <array>

namespace x64arm::crt_lowio_exports {
struct Field {std::string_view name;unsigned offset;};
inline constexpr Field invalid{"__badioinfo",0x300};
inline constexpr Field table{"__pioinfo",0x400};
inline constexpr std::array fields{invalid,table};
inline constexpr std::span<const Field> exports(std::string_view module,bool x86){
    const auto* owner=crt_locale_exports::provider(module);
    if(!owner || (owner->win32_only && !x86))return {};
    return fields;
}
inline constexpr unsigned record_size(unsigned version,bool x86){
    return version<80?crt_lowio::layout(x86).stride:(x86?64U:88U);
}
// VC8～VC12 的臨界區段後接編碼與其餘兩個預讀位元組，再接 8 位元組對齊的讀取位置。
struct ExtendedLayout {
    unsigned mode,read_start,translated,dbcs,dbcs_used;
    constexpr unsigned lookahead(unsigned index,bool x86)const{
        return index?mode+index:crt_lowio::layout(x86).lookahead;
    }
};
inline constexpr ExtendedLayout extended_layout(bool x86){
    return x86?ExtendedLayout{36,40,48,52,56}:ExtendedLayout{56,64,72,76,80};
}
inline unsigned char encode_mode(std::uint32_t flags){
    return static_cast<unsigned char>(crt_lowio::text_mode(flags))|((flags&crt_lowio::unicode)?0x80:0);
}
inline constexpr std::uint32_t decode_mode(unsigned value,std::uint32_t flags){
    return (flags&~(crt_lowio::utf8|crt_lowio::utf16|crt_lowio::unicode))|
        ((value&0x7f)==1?crt_lowio::utf8:(value&0x7f)==2?crt_lowio::utf16:0)|
        (value&0x80?crt_lowio::unicode:0);
}
inline std::uint64_t versioned_record(const std::array<std::uint64_t,crt_lowio::block_count>& blocks,
                                     unsigned fd,bool x86){
    if(fd>=crt_lowio::descriptor_limit)return 0;
    const auto base=blocks[fd/crt_lowio::records_per_block];
    return base?base+(fd%crt_lowio::records_per_block)*record_size(80,x86):0;
}
static_assert(invalid.offset+record_size(120,false)<=table.offset);
static_assert(table.offset+crt_lowio::block_count*8<=crt_exit_exports::state_offset);
}
