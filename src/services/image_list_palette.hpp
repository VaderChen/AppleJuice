#pragma once
#include "x64arm/windows_gui.hpp"

namespace x64arm {
inline unsigned image_list_palette_depth(std::uint32_t flags){
    const auto depth=flags&0xfeU;
    return depth==8?8U:depth==0 || depth==4?4U:0U;
}
inline unsigned dib_palette_index(std::span<const std::uint8_t> row,std::size_t x,unsigned depth){
    return (row[x*depth/8]>>(8-depth-x*depth%8))&((1U<<depth)-1U);
}
inline void store_dib_palette_index(std::span<std::uint8_t> row,std::size_t x,unsigned depth,unsigned index){
    const auto shift=8-depth-x*depth%8;
    auto& byte=row[x*depth/8];
    byte=static_cast<std::uint8_t>((byte&~(((1U<<depth)-1U)<<shift))|(index<<shift));
}

void initialize_image_list_palette(GuiImageList& list);
std::vector<std::uint8_t> index_image_list_icon(
    GuiIcon& icon,std::span<const std::uint32_t> palette,std::vector<std::uint8_t> source_indices={});
GuiBitmap decode_dib_bitmap(std::span<const std::uint8_t> bytes,bool preserve_alpha,std::vector<std::uint8_t>* indices);
}
