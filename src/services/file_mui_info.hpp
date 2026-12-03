#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace x64arm::file_mui {

// FILEMUIINFO 在兩種客體 ABI 都從第 72 位元組開始存放可變資料，最小結構包含 8 位元組預留空間。
constexpr std::uint32_t payload_offset=72, minimum_size=80;
struct Information {
    std::uint32_t type{1};
    std::span<const std::uint8_t> checksum, service_checksum, language;
    std::span<const std::uint8_t> main_ids, main_names, mui_ids, mui_names;
};

inline std::uint32_t word(std::span<const std::uint8_t> bytes,std::size_t offset){
    std::uint32_t value{};
    for(unsigned i=0;i<4;++i)value|=std::uint32_t{bytes[offset+i]}<<(i*8);
    return value;
}

// PE 的 MUI/1 資源以位元組偏移描述各區。先驗證所有區段，才允許寫入客體。
inline std::uint32_t decode(std::span<const std::uint8_t> bytes,Information& info){
    constexpr std::size_t config_size=132;
    if(bytes.size()<4)return 193;
    if(word(bytes,0)!=0xfecdfecdU)return 15102;
    if(bytes.size()<config_size)return 193;
    const auto size=word(bytes,4);
    if(size<config_size || size>bytes.size())return 193;
    enum Field { main_names,main_ids,mui_names,mui_ids,language,fallback };
    std::array<std::span<const std::uint8_t>,6> fields{};
    for(std::size_t i=0;i<fields.size();++i){
        const auto start=word(bytes,84+8*i), length=word(bytes,88+8*i);
        if(!length)continue;
        if(start<config_size || start>size || length>size-start)return 193;
        const bool ids=i==main_ids || i==mui_ids;
        if(length%(ids?4:2))return 193;
        fields[i]=bytes.subspan(start,length);
        if(!ids && (fields[i][length-1] || fields[i][length-2]))return 193;
    }
    const auto kind=word(bytes,16);
    if(!(kind&3))return 0;
    const bool main=(kind&1)!=0;
    info.type=main?2:4;
    info.checksum=bytes.subspan(44,16);
    info.service_checksum=bytes.subspan(28,16);
    info.language=fields[main?fallback:language];
    if(main){
        info.main_ids=fields[main_ids];
        info.main_names=fields[main_names];
    }
    info.mui_ids=fields[main?mui_ids:main_ids];
    info.mui_names=fields[main?mui_names:main_names];
    return 0;
}

struct Part {
    std::uint32_t offset_field;
    std::span<const std::uint8_t> bytes;
};

inline std::array<Part,5> parts(const Information& info,std::uint32_t flags){
    using Bytes=std::span<const std::uint8_t>;
    return {{{44,(flags&4)?info.language:Bytes{}},
             {52,(flags&8)?info.main_ids:Bytes{}}, {56,(flags&8)?info.main_names:Bytes{}},
             {64,(flags&8)?info.mui_ids:Bytes{}}, {68,(flags&8)?info.mui_names:Bytes{}}}};
}
}
