#pragma once
#include "x64arm/windows_gui.hpp"
namespace x64arm {
struct RasterBlit {
    // 低八位是 ROP3；此旗標讓來源矩形在目的邏輯座標內重複取樣。
    static constexpr std::uint32_t repeat_source = 0x100;
    static constexpr std::uint32_t bilinear = 0x200, bicubic = 0x400;
    static constexpr std::uint32_t preserve_destination_alpha = 0x800;
    static constexpr std::uint32_t match_key_alpha = 0x1000, apply_rop_to_alpha = 0x2000;
    std::uint32_t operation{0xcc},transparent{UINT32_MAX};
    GuiDraw brush;
};
// 持續像素表面；所有繪圖依呼叫順序生效，讀回時同步 GPU。
class RasterSurface {
public:
    virtual ~RasterSurface() = default;
    virtual std::uint32_t width() const = 0;
    virtual std::uint32_t height() const = 0;
    virtual void draw(const GuiDraw&,RasterSurface* pattern=nullptr) = 0;
    // 同步既有表面的 CPU 像素；保留 allocation，等待先前 GPU 使用完成後才寫入。
    virtual void upload(std::span<const std::uint32_t>,bool preserve_alpha=false) = 0;
    // 共用映射由呼叫端保管；返回前完成 GPU 讀取，不保留映射指標。
    virtual void import_frame(void*,std::size_t,std::uint32_t,std::uint32_t,std::shared_ptr<void> = {}){throw std::runtime_error("後端缺少共用影格匯入");}
    virtual void set_dib_alpha(bool) = 0;
    virtual void set_transparent(bool) {}
    // 視窗即將顯示。隱藏期間可能已放掉呈現圖層，實作須在返回前備妥目前內容。
    virtual void resume_presentation() {}
    virtual void blit(RasterSurface&,const std::array<std::int32_t,4>& destination,
                      const std::array<std::int32_t,4>& source,const GuiDc&,std::uint32_t blend,
                      const RasterBlit& options={},RasterSurface* pattern=nullptr) = 0;
    virtual GuiBitmap snapshot() = 0;
    virtual std::uint32_t pixel(std::uint32_t,std::uint32_t) = 0;
    virtual void flush(bool wait = false) = 0;
    // 完成 GDI 批次並使像素可讀。視窗的合成可留到下一個顯示週期。
    virtual void synchronize_batch() { flush(true); }
    virtual std::string renderer() const = 0;
};
struct RasterCoverageBlend {
    std::uint32_t foreground{},uncorrected{};
    RasterSurface* gamma{}; // 一列連續的 256 項 gamma 與 256 項反 gamma，取紅色通道。
};
void blend_raster_coverage(RasterSurface& target,RasterSurface& coverage,const GuiRect& destination,
                           const GuiRect& source,const GuiDc&,const RasterCoverageBlend&);
std::shared_ptr<RasterSurface> make_hardware_raster(std::uint32_t width,std::uint32_t height,
    std::span<const std::uint32_t> pixels = {},void* view = nullptr);
}
