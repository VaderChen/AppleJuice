#pragma once

#include "kmt_pinned_read.hpp"
#include "x64arm/raster_surface.hpp"
#include "x64arm/windows_dib_rows.hpp"

namespace x64arm {
inline std::uint64_t kmt_allocation_bitmap(const GuiState& gui,const GuiState::KmtBacking& storage){
    if(!storage.address)return 0;
    std::uint64_t handle=0;
    const GuiBitmap* match=nullptr;
    for(const auto& [id,bitmap]:gui.bitmaps){
        if(bitmap.dib_address!=storage.address || !bitmap.stride || std::uint64_t(bitmap.stride)*bitmap.height>storage.size)continue;
        // 同址可有不同的 DIB 描述。沒有足夠資料判斷格式時，不取用任一個描述。
        if(match){
            if(bitmap.width!=match->width || bitmap.signed_height!=match->signed_height || bitmap.stride!=match->stride ||
               bitmap.bits_per_pixel!=match->bits_per_pixel || bitmap.dib_masks!=match->dib_masks ||
               bitmap.dib_palette!=match->dib_palette)return 0;
        }else{
            match=&bitmap;
            handle=id;
        }
    }
    return handle;
}

// 佇列持有原始配置的頁鎖與格式。之後即使客體重用該位址，仍以原頁完成工作。
struct KmtQueuedDib {
    std::vector<GuestMemory::PinnedSlice> pages;
    std::uint32_t width,height,stride;
    bool top_down;
    unsigned depth;
    std::array<std::uint32_t,4> masks;
    std::vector<std::uint32_t> palette;

    std::size_t row_offset(unsigned y) const {return std::size_t(top_down?y:height-1-y)*stride;}
    std::vector<std::uint8_t> read_bytes() const {
        std::vector<std::uint8_t> bytes(std::size_t(stride)*height);
        if(!read_kmt_pinned_bytes(pages,bytes))throw std::runtime_error("KMT 無法讀取已釘選的映射");
        return bytes;
    }
    std::shared_ptr<RasterSurface> upload() const {
        const auto bytes=read_bytes();
        std::vector<std::uint32_t> pixels(std::size_t(width)*height);
        const DibRowCodec codec(depth,masks,palette);
        for(unsigned y=0;y<height;++y){
            if(!codec.decode(std::span(bytes).subspan(row_offset(y),stride),
                             std::span(pixels).subspan(std::size_t(y)*width,width)))
                throw std::runtime_error("KMT 掃描列格式不符");
        }
        auto result=make_hardware_raster(width,height);
        if(!result)throw std::runtime_error("KMT 無法建立來源表面");
        result->set_dib_alpha(depth==32);
        result->upload(pixels,true);
        return result;
    }
};
}
