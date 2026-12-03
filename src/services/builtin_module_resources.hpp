#pragma once

#include "builtin_version.hpp"
#include <span>
#include <stdexcept>

namespace x64arm {
namespace builtin_resource_detail {
using builtin_version_detail::Bytes;
using builtin_version_detail::align;
inline void put(Bytes& bytes,std::size_t at,unsigned width,std::size_t value) {
    if (value>(width==2?UINT16_MAX:UINT32_MAX)) throw std::length_error("內建 PE 資源欄位過大");
    builtin_version_detail::put(bytes,at,width,static_cast<std::uint32_t>(value));
}

struct Message {
    std::uint32_t id;
    std::u16string_view english, traditional_chinese;
};
inline constexpr Message quartz_messages[]{
#include "quartz_messages.inc"
};
static_assert([] {
    for (std::size_t i=1;i<std::size(quartz_messages);++i)
        if (quartz_messages[i-1].id>=quartz_messages[i].id) return false;
    return true;
}());

inline Bytes quartz_message_table(bool chinese) {
    // MESSAGE_RESOURCE_BLOCK 只能以連續識別碼編索引，保留各區塊之間的空號。
    std::size_t blocks=1;
    for (std::size_t i=1;i<std::size(quartz_messages);++i)
        if (quartz_messages[i].id!=quartz_messages[i-1].id+1) ++blocks;
    Bytes bytes(4+12*blocks);
    put(bytes,0,4,blocks);
    std::size_t block=4;
    for (std::size_t i=0;i<std::size(quartz_messages);++i) {
        const auto& message=quartz_messages[i];
        if (!i || message.id!=quartz_messages[i-1].id+1) {
            if (i) block+=12;
            put(bytes,block,4,message.id);
            put(bytes,block+8,4,bytes.size());
        }
        put(bytes,block+4,4,message.id);
        const auto begin=bytes.size();
        bytes.resize(begin+4);
        const auto text=utf16_bytes(chinese?message.traditional_chinese:message.english);
        bytes.insert(bytes.end(),text.begin(),text.end());
        align(bytes);
        put(bytes,begin,2,bytes.size()-begin);
        put(bytes,begin+2,2,1);
    }
    return bytes;
}

// 輸入依 PE 的類型、名稱、語言排序，目錄內的偏移相對於資源區段，資料位址使用映像 RVA。
struct Leaf {
    std::array<std::uint16_t,3> keys;
    const Bytes& payload;
};
inline std::size_t append_directory(Bytes& bytes,std::uint32_t rva,std::span<const Leaf> leaves,unsigned level) {
    align(bytes);
    const auto dir=bytes.size();
    std::size_t count=1;
    for (std::size_t i=1;i<leaves.size();++i)
        if (leaves[i].keys[level]!=leaves[i-1].keys[level]) ++count;
    bytes.resize(dir+16+8*count);
    put(bytes,dir+14,2,count);
    auto slot=dir+16;
    while (!leaves.empty()) {
        const auto key=leaves.front().keys[level];
        std::size_t group=1;
        while (group<leaves.size() && leaves[group].keys[level]==key) ++group;
        put(bytes,slot,4,key);
        if (level<2) {
            const auto child=append_directory(bytes,rva,leaves.first(group),level+1);
            put(bytes,slot+4,4,0x80000000U|child);
        } else {
            align(bytes);
            const auto entry=bytes.size();
            const auto& payload=leaves.front().payload;
            bytes.resize(entry+16);
            put(bytes,slot+4,4,entry);
            put(bytes,entry,4,rva+bytes.size());
            put(bytes,entry+4,4,payload.size());
            put(bytes,entry+8,4,1200);
            bytes.insert(bytes.end(),payload.begin(),payload.end());
        }
        slot+=8;
        leaves=leaves.subspan(group);
    }
    return dir;
}
}
inline std::vector<std::uint8_t> builtin_module_resources(std::string_view name,std::uint32_t rva) {
    if (name!="quartz.dll") return builtin_version_resource(name,rva);
    using namespace builtin_resource_detail;
    static const auto chinese=quartz_message_table(true);
    static const auto english=quartz_message_table(false);
    const auto version=builtin_version_info(name);
    const Leaf leaves[]{{{11,1,0x404},chinese},{{11,1,0x409},english},{{16,1,0x409},version}};
    Bytes bytes;
    append_directory(bytes,rva,leaves,0);
    return bytes;
}
}
