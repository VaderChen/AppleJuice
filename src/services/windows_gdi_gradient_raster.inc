namespace {
struct GdiGradient {
    struct Vertex {
        std::int32_t x{},y{};
        std::array<std::uint16_t,4> channels{};
    };
    std::vector<Vertex> vertices;
    std::vector<std::array<std::uint32_t,3>> meshes;
    std::uint32_t mode{};
};
static_assert(sizeof(GdiGradient::Vertex)==16);

std::optional<GdiGradient> gdi_gradient_read(const GuestMemory& memory,std::uint64_t points,std::uint32_t count,
        std::uint64_t indices,std::uint32_t meshes,std::uint32_t mode){
    if(mode>2 || (count && !points) || (meshes && (!indices || !count)))return {};
    constexpr std::uint32_t limit=1048576;
    if(count>limit || meshes>limit)throw std::bad_alloc{};
    GdiGradient gradient;
    gradient.mode=mode;
    if(!meshes)return gradient;
    const unsigned corners=mode==2?3:2;
    const auto index_bytes=std::size_t{meshes}*corners*sizeof(std::uint32_t);
    gradient.vertices.resize(count);
    gradient.meshes.resize(meshes);
    memory.read(GuestAddress{points},{reinterpret_cast<std::uint8_t*>(gradient.vertices.data()),
                                     gradient.vertices.size()*sizeof(GdiGradient::Vertex)});
    memory.check(GuestAddress{indices},index_bytes,Access::Read);
    for(auto& mesh:gradient.meshes)for(unsigned corner=0;corner<corners;++corner){
        const auto value=static_cast<std::uint32_t>(memory.load(GuestAddress{indices},32));
        if(value>=count)return {};
        mesh[corner]=value;
        indices+=sizeof(value);
    }
    return gradient;
}

struct GdiGradientPatch {
    GuiRect bounds{};
    std::vector<std::uint32_t> pixels;
};

template<class Draw>
void gdi_gradient_raster(const GdiGradient& gradient,const GuiTransform& transform,const GuiRect& clip,Draw&& draw){
    const auto determinant=transform[0]*transform[3]-transform[1]*transform[2];
    if(!std::isfinite(determinant) || std::abs(determinant)<1e-15 || gui_rect_empty(clip))return;
    const auto mapped=[&](double x,double y){
        return std::array{x*transform[0]+y*transform[2]+transform[4],x*transform[1]+y*transform[3]+transform[5]};
    };
    const auto cross=[](const auto& from,const auto& to,const auto& point){
        return (to[0]-from[0])*(point[1]-from[1])-(to[1]-from[1])*(point[0]-from[0]);
    };
    const bool triangle=gradient.mode==2;
    for(const auto& mesh:gradient.meshes){
        const auto& a=gradient.vertices[mesh[0]];
        const auto& b=gradient.vertices[mesh[1]];
        const auto& c=gradient.vertices[mesh[2]];
        if(!triangle && (a.x==b.x || a.y==b.y))continue;
        const std::array corners{mapped(a.x,a.y),mapped(b.x,b.y),
            triangle?mapped(c.x,c.y):mapped(a.x,b.y), triangle?mapped(c.x,c.y):mapped(b.x,a.y)};
        if(std::any_of(corners.begin(),corners.end(),[](const auto& p){return !std::isfinite(p[0]) || !std::isfinite(p[1]);}))continue;
        auto low=corners.front(),high=corners.front();
        for(const auto& p:corners)for(unsigned axis=0;axis<2;++axis){
            low[axis]=std::min(low[axis],p[axis]);
            high[axis]=std::max(high[axis],p[axis]);
        }
        GuiRect bounds{};
        for(unsigned axis=0;axis<2;++axis){
            bounds[axis]=static_cast<std::int32_t>(std::max(static_cast<double>(clip[axis]),
                std::min(std::floor(low[axis]),static_cast<double>(clip[axis+2]))));
            bounds[axis+2]=static_cast<std::int32_t>(std::min(static_cast<double>(clip[axis+2]),
                std::max(std::ceil(high[axis]),static_cast<double>(clip[axis]))));
        }
        if(gui_rect_empty(bounds))continue;
        const auto area=triangle?cross(corners[0],corners[1],corners[2]):1.0;
        if(!std::isfinite(area) || std::abs(area)<1e-15)continue;
        const auto sign=area>0?1.0:-1.0;
        const auto covered_edge=[sign](const auto& start,const auto& end,double value){
            const auto dy=(end[1]-start[1])*sign,dx=(end[0]-start[0])*sign;
            return value*sign>0 || (value==0 && (dy<0 || (dy==0 && dx>0)));
        };
        const auto width=static_cast<std::size_t>(bounds[2]-bounds[0]);
        GdiGradientPatch patch{bounds,std::vector<std::uint32_t>(width*static_cast<std::size_t>(bounds[3]-bounds[1]))};
        auto out=patch.pixels.begin();
        for(auto y=bounds[1];y<bounds[3];++y)for(auto x=bounds[0];x<bounds[2];++x,++out){
            const std::array point{x+0.5,y+0.5};
            double wa=0,wb=0,wc=0;
            if(triangle){
                const auto e1=cross(corners[1],corners[2],point),e2=cross(corners[2],corners[0],point),e3=cross(corners[0],corners[1],point);
                // 共邊只由上／左邊納入，避免相鄰三角形的共邊被繪製兩次。
                if(!covered_edge(corners[1],corners[2],e1) || !covered_edge(corners[2],corners[0],e2) ||
                   !covered_edge(corners[0],corners[1],e3))continue;
                wa=e1/area;wb=e2/area;wc=e3/area;
            }else{
                const auto dx=point[0]-transform[4],dy=point[1]-transform[5];
                const auto lx=(transform[3]*dx-transform[2]*dy)/determinant;
                const auto ly=(transform[0]*dy-transform[1]*dx)/determinant;
                if(!(lx>=std::min(a.x,b.x) && lx<std::max(a.x,b.x) &&
                     ly>=std::min(a.y,b.y) && ly<std::max(a.y,b.y)))continue;
                wb=gradient.mode==0?(lx-a.x)/(static_cast<double>(b.x)-a.x):(ly-a.y)/(static_cast<double>(b.y)-a.y);
                wa=1-wb;
            }
            std::uint32_t color=0xff000000U;
            for(unsigned channel=0;channel<3;++channel){
                const auto value=(a.channels[channel]*wa+b.channels[channel]*wb+c.channels[channel]*wc)/256.0;
                color|=static_cast<std::uint32_t>(std::clamp(std::round(value),0.0,255.0))<<(channel*8);
            }
            *out=color;
        }
        draw(patch);
    }
}

void gdi_gradient_blit(RasterSurface& target,const GdiGradientPatch& patch,const GuiDc& device){
    const auto width=patch.bounds[2]-patch.bounds[0],height=patch.bounds[3]-patch.bounds[1];
    const auto source=make_hardware_raster(static_cast<std::uint32_t>(width),static_cast<std::uint32_t>(height));
    source->set_dib_alpha(true);
    source->upload(patch.pixels,true);
    RasterBlit options;
    options.operation|=RasterBlit::preserve_destination_alpha;
    target.blit(*source,patch.bounds,{0,0,width,height},device,0x01ff0000U,options);
}
}
