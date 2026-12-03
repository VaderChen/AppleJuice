namespace {
struct GdiPlgMap {
    using Wide=__int128_t;
    std::int64_t ax,ay,ux,uy,vx,vy;
    std::int32_t width,height;
    Wide determinant;

    GdiPlgMap(const std::array<std::int32_t,6>& p,std::int32_t w,std::int32_t h)
        :ax(p[0]),ay(p[1]),ux(std::int64_t{p[2]}-p[0]),uy(std::int64_t{p[3]}-p[1]),
         vx(std::int64_t{p[4]}-p[0]),vy(std::int64_t{p[5]}-p[1]),width(w),height(h),
         determinant(Wide{ux}*vy-Wide{uy}*vx){}

    std::array<Wide,2> numerators(std::int64_t x,std::int64_t y)const{
        const auto dx=x-ax,dy=y-ay;
        return {Wide{dx}*vy-Wide{dy}*vx,Wide{ux}*dy-Wide{uy}*dx};
    }
    bool nearest(std::int32_t x,std::int32_t y,std::array<std::int32_t,2>& pixel)const{
        const auto n=numerators(std::int64_t{x}*16,std::int64_t{y}*16);
        for(const auto v:n)if(determinant>0?(v<0 || v>=determinant):(v>0 || v<=determinant))return false;
        pixel={static_cast<std::int32_t>(n[0]*width/determinant),static_cast<std::int32_t>(n[1]*height/determinant)};
        return true;
    }
    std::array<double,2> point(std::int64_t x,std::int64_t y)const{
        const auto n=numerators(x,y);
        const auto divisor=static_cast<double>(determinant);
        return {static_cast<double>(n[0]*width)/divisor,static_cast<double>(n[1]*height)/divisor};
    }
    bool metal_exact(const GuiTransform& transform,const GuiRect& clip)const{
        const auto inverse=gui_inverse(transform);
        if(!inverse)return false;
        const auto o=numerators(-8,-8);
        const std::array<Wide,6> scaled{Wide{16}*vy*width,-Wide{16}*uy*height,
                                      -Wide{16}*vx*width,Wide{16}*ux*height,o[0]*width,o[1]*height};
        std::array<double,6> coefficients{};
        for(unsigned i=0;i<coefficients.size();++i){
            const auto n=scaled[i]*256;
            if(n%determinant)return false;
            const auto exact=static_cast<double>(n/determinant);
            if(std::abs(exact)>4194304 || static_cast<double>(static_cast<float>((*inverse)[i]))*256!=exact)return false;
            coefficients[i]=std::abs(exact);
        }
        // 紋理座標使用 float。驗證兩個乘加在像素中心的二進位格點上可精確表示。
        for(unsigned axis=0;axis<2;++axis)
            if(coefficients[axis]*clip[2]+coefficients[axis+2]*clip[3]+coefficients[axis+4]>4194304)return false;
        return true;
    }
};

struct GdiPlgPolygon {
    using Point=std::array<double,2>;
    std::array<Point,12> vertices{};
    unsigned count{};

    void clip(unsigned axis,double edge,bool keep_above){
        if(!count)return;
        GdiPlgPolygon output;
        auto previous=vertices[count-1];
        auto distance=[&](const Point& p){return keep_above?p[axis]-edge:edge-p[axis];};
        auto prior=distance(previous);
        for(unsigned i=0;i<count;++i){
            const auto current=vertices[i];
            const auto delta=distance(current);
            if((prior<0 && delta>0) || (prior>0 && delta<0)){
                const auto t=prior/(prior-delta);
                auto crossing=Point{previous[0]+(current[0]-previous[0])*t,previous[1]+(current[1]-previous[1])*t};
                crossing[axis]=edge;
                output.vertices[output.count++]=crossing;
            }
            if(delta>=0)output.vertices[output.count++]=current;
            previous=current;prior=delta;
        }
        *this=output;
    }
    double area()const{
        if(count<3)return 0;
        double twice=0;
        const auto& a=vertices.front();
        for(unsigned i=1;i+1<count;++i){
            const auto& b=vertices[i];
            const auto& c=vertices[i+1];
            twice+=(b[0]-a[0])*(c[1]-a[1])-(b[1]-a[1])*(c[0]-a[0]);
        }
        return std::abs(twice)*0.5;
    }
};

std::uint32_t gdi_plg_filter(const GdiPlgMap& map,std::int32_t x,std::int32_t y,const std::array<std::int32_t,2>& center,
        std::span<const std::uint32_t> source,std::span<const std::uint32_t> mask,const GdiDriverBlitXlate& xlate,
        const GdiDriverColor& src_colors,const GdiDriverColor& dst_colors,const GdiDriverColorAdjustment& adjustment,
        const std::array<bool,2>& reduce,std::uint32_t mode){
    const auto left=std::int64_t{x}*16-8,top=std::int64_t{y}*16-8;
    GdiPlgPolygon footprint{{map.point(left,top),map.point(left+16,top),
        map.point(left+16,top+16),map.point(left,top+16)},4};
    const bool halftone=mode==4;
    const std::array dimensions{map.width,map.height};
    for(unsigned axis=0;axis<2;++axis){
        const bool whole=halftone || reduce[axis];
        footprint.clip(axis,whole?0:center[axis],true);
        footprint.clip(axis,whole?dimensions[axis]:center[axis]+1,false);
    }
    auto lo=footprint.vertices.front(),hi=lo;
    for(unsigned i=1;i<footprint.count;++i)for(unsigned axis=0;axis<2;++axis){
        lo[axis]=std::min(lo[axis],footprint.vertices[i][axis]);
        hi[axis]=std::max(hi[axis],footprint.vertices[i][axis]);
    }
    const auto first_x=std::max(0,static_cast<std::int32_t>(std::floor(lo[0])));
    const auto first_y=std::max(0,static_cast<std::int32_t>(std::floor(lo[1])));
    const auto end_x=std::min(map.width,static_cast<std::int32_t>(std::ceil(hi[0])));
    const auto end_y=std::min(map.height,static_cast<std::int32_t>(std::ceil(hi[1])));
    auto packed=mode==1?UINT32_MAX:0;
    double weight=0;
    std::array<double,4> sum{};
    for(auto sy=first_y;sy<end_y;++sy)for(auto sx=first_x;sx<end_x;++sx){
        const auto i=static_cast<std::size_t>(sy)*static_cast<std::size_t>(map.width)+static_cast<std::size_t>(sx);
        if(!mask.empty() && !mask[i])continue;
        auto cell=footprint;
        cell.clip(0,sx,true);cell.clip(0,sx+1,false);cell.clip(1,sy,true);cell.clip(1,sy+1,false);
        const auto area=cell.area();
        if(!(area>0))continue;
        const auto pixel=xlate.translate(source[i]);
        weight+=area;
        if(halftone){
            const auto decoded=xlate.identity()?src_colors.decode(pixel):dst_colors.decode(pixel);
            const auto color=adjustment.neutral()?decoded:adjustment.apply(decoded);
            for(unsigned channel=0;channel<4;++channel)sum[channel]+=area*((color>>(channel*8))&255U);
        }else if(mode==1)packed&=pixel;
        else packed|=pixel;
    }
    if(weight==0){
        const auto i=static_cast<std::size_t>(center[1])*static_cast<std::size_t>(map.width)+static_cast<std::size_t>(center[0]);
        const auto pixel=xlate.translate(source[i]);
        if(!halftone)return pixel;
        return adjustment.apply(xlate.identity()?src_colors.decode(pixel):dst_colors.decode(pixel));
    }
    if(!halftone)return packed;
    std::uint32_t color=0;
    for(unsigned channel=0;channel<4;++channel)
        color|=static_cast<std::uint32_t>(std::clamp(std::round(sum[channel]/weight),0.0,255.0))<<(channel*8);
    return color;
}
}
