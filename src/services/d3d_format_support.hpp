#pragma once
#include "x64arm/windows_graphics.hpp"
#include <cstdint>
#include <optional>

// D3D10／11／12 共用的格式能力：依共用後端（Metal）的實際能力回報。FORMAT_SUPPORT1 與 FORMAT_SUPPORT2 的共同位元兩代相同，
// D3D12 專屬位元由 d3d12_format_support 補上。
namespace x64arm::detail {
inline std::optional<std::uint32_t> d3d_format_support(NativeGraphics& native,std::uint32_t f,bool legacy=false) {
    std::uint32_t support=0;
    if(native.graphics_samples_supported(f,1)){
        support=0x1U|0x10U|0x20U|0x40U|0x80U|0x100U|0x200U|0x1000U|0x4000U;
        if(f==67)support&=~0x4000U;
        if(f>=5 && f<=8){support&=~0x4000U;if(f!=6)support&=~0x200U;if(f==5)support&=~0x101U;}
        const bool combined=(f>=19 && f<=22) || (f>=44 && f<=47),depth=combined || f==40 || f==55;
        if(depth){
            support=0x20U|0x1000U|0x20000U;
            if(f==20 || f==40 || f==45 || f==55)support|=0x10000U;
            else if(f==21 || f==46)support|=0x100U|0x200U|0x400U;
            else if(f==22 || f==47)support|=0x100U;
            if(f==19 || f==44)support|=0x100000U;
        }
        const bool bc=graphics_format_bc_family(f)!=0;
        if(const auto family=graphics_format_bc_family(f)){support=0x20U|0x40U|0x80U|0x1000U;if(f!=family)support|=0x100U|0x200U;}
        if(native.graphics_samples_supported(f,2)){
            if(!depth || f==20 || f==40 || f==45 || f==55)support|=0x200000U;
            if(!depth)support|=0x40000U;
            if(f==21 || f==22 || f==46 || f==47)support|=0x400000U;
        }
        if(!depth && !bc && !legacy){
            const bool integer=f==3 || f==4 || f==12 || f==14 || f==17 || f==18 || f==25 || f==30 || f==32 || f==36 || f==38 ||
                f==42 || f==43 || f==50 || f==52 || f==57 || f==59 || f==62 || f==64;
            const bool srgb=f==29 || f==72 || f==74 || f==76 || f==91 || f==93 || f==99;
            support|=0x20000U; // CPU_LOCKABLE：staging 資源可映射。
            if(support&0x200U)support|=0x800000U; // SHADER_GATHER
            if((support&0x4000U) && !integer){
                support|=0x8000U; // BLENDABLE
                if(f!=2 && f!=16 && f!=41)support|=0x2000U; // MIP_AUTOGEN（32 位元浮點不保證可濾波）
            }
            // TYPED_UNORDERED_ACCESS_VIEW：Metal 可由著色器寫入的色彩格式；sRGB、共用指數、打包 16 位元、A8 與 RGB32 不可。
            if(!srgb && f!=65 && f!=67 && f!=68 && f!=69 && f!=85 && f!=86 && f!=115 && !(f>=5 && f<=8))support|=0x2000000U;
            if(f==10 || f==24 || f==28 || f==29 || f==87 || f==91)support|=0x80000U; // DISPLAY（scanout 格式）
        }
        if((support&0x400U) && !legacy)support|=0x4000000U; // SHADER_GATHER_COMPARISON
    }else if(native.graphics_vertex_format_supported(f))support=1;else return std::nullopt;
    if(native.graphics_vertex_format_supported(f))support|=2;
    if(f==42 || f==57)support|=4; // IA_INDEX_BUFFER：R32_UINT／R16_UINT
    return support;
}
inline std::uint32_t d3d_format_support2(NativeGraphics& native,std::uint32_t f,bool legacy=false) {
    if(legacy)return 0;
    const auto support=d3d_format_support(native,f,legacy);if(!support)return 0;std::uint32_t value=0;
    if(*support&0x2000000U)value|=0x80U; // UAV_TYPED_STORE
    // UAV_TYPED_LOAD：R32 三種格式一律可讀；其餘可寫入的色彩格式依後端的讀寫貼圖能力。
    if(f==41 || f==42 || f==43 || ((*support&0x2000000U) && native.graphics_typed_uav_load_supported()))value|=0x40U;
    if(f==42 || f==43)value|=0x3fU; // R32_UINT／SINT 的原子加、位元、比較交換、交換與極值
    return value;
}
// FORMAT_INFO 的平面數：深度＋模板格式（含只看其中一個平面的檢視格式）為 2，影片格式依其平面配置，其餘色彩格式為 1；
// 沒有這個 DXGI 格式時回傳 0。這是格式本身的性質，與裝置能否使用該格式無關。
constexpr unsigned dxgi_format_plane_count(std::uint32_t f) noexcept {
    if((f>=19 && f<=22) || (f>=44 && f<=47))return 2;
    if((f>=103 && f<=106) || f==110 || f==130)return 2; // NV12、P010、P016、420_OPAQUE、NV11、P208。
    if(f==131 || f==132)return 3; // V208、V408。
    return f<=115 || (f>=189 && f<=191)?1:0;
}
struct D3D12FormatSupport {std::uint32_t support1{},support2{};};
// D3D12 沒有 MIP_AUTOGEN 與 CPU_LOCKABLE；另外回報轉型、多重取樣讀取、比較取樣與磚狀資源。不支援的格式兩組都是 0。
inline D3D12FormatSupport d3d12_format_support(NativeGraphics& native,std::uint32_t f) {
    const auto shared=d3d_format_support(native,f);if(!shared)return {};
    D3D12FormatSupport out{*shared&~0x22000U,d3d_format_support2(native,f)};
    const bool texture=(*shared&0x20U)!=0,bc=graphics_format_bc_family(f)!=0;
    const bool depth=(f>=19 && f<=22) || (f>=44 && f<=47) || f==40 || f==55;
    // CAST_WITHIN_BIT_LAYOUT：同一無型別家族內可重新解讀；沒有無型別家族的打包格式除外。
    if(texture && f!=26 && f!=65 && f!=67 && f!=68 && f!=69 && f!=85 && f!=86 && f!=115)out.support1|=0x100000U;
    if(f==28 || f==29 || f==87 || f==91)out.support1|=0x1000000U; // BACK_BUFFER_CAST
    if((f>=2 && f<=4) || (f>=6 && f<=8) || (f>=16 && f<=18) || (f>=41 && f<=43))out.support1|=0x8U; // SO_BUFFER：32 位元分量
    if(!depth && (out.support1&0x200000U) && (out.support1&0x100U))out.support1|=0x400000U; // MULTISAMPLE_LOAD
    if(f==41 || f==56)out.support1|=0x400U|0x4000000U; // 單一分量浮點／正規化色彩也可做比較取樣
    if(texture && !(f>=5 && f<=8) && (bc || depth || (out.support1&0x4000U)) && native.graphics_tiled_supported())out.support2|=0x200U; // TILED
    return out;
}
}
