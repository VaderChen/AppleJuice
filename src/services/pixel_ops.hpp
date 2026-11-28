#pragma once
#include <algorithm>
#include <cstdint>

namespace x64arm::pixel_ops {
// 8 位元色彩通道的 alpha 預乘與還原（四捨五入）。GDI+、WIC、圖示、OLE 圖片與紋理載入共用同一組公式，
// 相同輸入在各 API 得到相同結果；alpha 為 0 時還原結果為 0。
constexpr std::uint8_t premultiply_channel(unsigned channel,unsigned alpha) noexcept {
    return static_cast<std::uint8_t>((channel*alpha+127U)/255U);
}
constexpr std::uint8_t unpremultiply_channel(unsigned channel,unsigned alpha) noexcept {
    return alpha?static_cast<std::uint8_t>(std::min(255U,(channel*255U+alpha/2U)/alpha)):std::uint8_t{0};
}
// 0xAARRGGBB 整個像素：alpha 不變，三個色彩通道逐一換算。
constexpr std::uint32_t premultiply_argb(std::uint32_t argb) noexcept {
    const auto a=argb>>24;std::uint32_t value=a<<24;
    for(unsigned shift=0;shift<24;shift+=8)value|=std::uint32_t{premultiply_channel((argb>>shift)&255U,a)}<<shift;
    return value;
}
constexpr std::uint32_t unpremultiply_argb(std::uint32_t pargb) noexcept {
    const auto a=pargb>>24;if(!a)return 0;
    std::uint32_t value=a<<24;
    for(unsigned shift=0;shift<24;shift+=8)value|=std::uint32_t{unpremultiply_channel((pargb>>shift)&255U,a)}<<shift;
    return value;
}
}
