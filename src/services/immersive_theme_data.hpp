#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

namespace x64arm::detail::immersive_theme {

struct Color {
    std::uint16_t type;
    std::uint32_t rgb;
    std::u16string_view suffix;
};

inline constexpr Color colors[]{
#include "immersive_theme_colors.inc"
};

constexpr int compare_names(std::u16string_view first, std::u16string_view second) {
    const auto fold=[](char16_t ch) { return ch>=u'A' && ch<=u'Z' ? ch+(u'a'-u'A') : ch; };
    for(std::size_t i=0;i<std::min(first.size(),second.size());++i) {
        const auto left=fold(first[i]),right=fold(second[i]);
        if(left!=right) return left-right;
    }
    return (first.size()>second.size())-(first.size()<second.size());
}

inline constexpr auto type_indices=[] {
    std::array<std::uint16_t,std::size(colors)> indices{};
    for(std::size_t i=0;i<indices.size();++i) indices.at(colors[i].type)=static_cast<std::uint16_t>(i);
    return indices;
}();

static_assert([] {
    for(std::size_t i=0;i<type_indices.size();++i) {
        if(colors[type_indices[i]].type!=i) return false;
        if(i && compare_names(colors[i-1].suffix,colors[i].suffix)>=0) return false;
    }
    return true;
}());

inline constexpr std::size_t name_limit=[] {
    std::size_t limit=0;
    for(const auto& entry:colors) limit=std::max(limit,entry.suffix.size());
    return limit;
}();

inline constexpr std::size_t data_capacity=[] {
    std::size_t bytes=std::size(colors)*8; // Win64 指標的大小也是兩種 ABI 的共同容量上限。
    for(const auto& entry:colors) bytes+=(entry.suffix.size()+1)*2;
    return (bytes+4095)&~std::size_t{4095};
}();

inline std::uint32_t type_from_name(std::u16string_view name) {
    constexpr std::u16string_view prefix=u"Immersive";
    if(compare_names(name.substr(0,prefix.size()),prefix)) return UINT32_MAX;
    name.remove_prefix(prefix.size());
    const auto found=std::lower_bound(std::begin(colors),std::end(colors),name,
        [](const auto& entry,auto suffix) { return compare_names(entry.suffix,suffix)<0; });
    return found!=std::end(colors) && !compare_names(found->suffix,name) ? found->type : UINT32_MAX;
}

constexpr std::uint32_t rgb_to_abgr(std::uint32_t rgb) {
    return 0xff000000U | ((rgb&0xffU)<<16) | (rgb&0xff00U) | ((rgb>>16)&0xffU);
}

}
