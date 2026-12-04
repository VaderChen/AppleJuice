#include "x64arm/raster_surface.hpp"
#include "../services/kmt_primary_surface.hpp"
namespace x64arm {
std::shared_ptr<RasterSurface> make_kmt_primary_raster(std::shared_ptr<KmtPrimarySurface>){return {};}
std::shared_ptr<RasterSurface> make_hardware_raster(std::uint32_t,std::uint32_t,std::span<const std::uint32_t>,void*) {return {};}
void blend_raster_coverage(RasterSurface&,RasterSurface&,const GuiRect&,const GuiRect&,const GuiDc&,const RasterCoverageBlend&){
    throw std::runtime_error("宿主缺少次像素繪圖後端");
}
}
