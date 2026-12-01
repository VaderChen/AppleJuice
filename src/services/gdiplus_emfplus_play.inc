// EMF+ 的實際筆刷、線段與矩形交給一般 GDI+ 向量後端；同一次列舉共用記錄物件表與圖形狀態。
using enum gdiplus_meta::RecordType;
std::vector<std::uint8_t> data(size);
if(size)memory.read(GuestAddress{arg(4)},data);
auto& info=g.graphics_state.at(active.graphics);
const auto dword=[&](std::size_t at){return emf_get(data,at);};
const auto number=[&](std::size_t at)->double{
    const auto f=std::bit_cast<float>(dword(at));
    if(!std::isfinite(f))throw std::invalid_argument("EMF+ 浮點資料無效");
    return f;
};
const auto update_world=[&]{
    const GuiTransform units{active.page[0],0,0,active.page[1],0,0};
    info.world=gui_multiply(gui_multiply(active.plus_world,units),active.destination);
    // GetDC 期間的普通 EMF 記錄可能改動 HDC 映射，EMF+ 的下一筆仍相對於原始裝置。
    auto& dc=gui_.contexts.at(active.dc);
    const auto& original=metafile_playback_->enumerations.at(active.table).original;
    dc.world=original.world;dc.graphics_mode=original.graphics_mode;dc.map_mode=original.map_mode;
    dc.window_origin=original.window_origin;dc.viewport_origin=original.viewport_origin;
    dc.window_extent=original.window_extent;dc.viewport_extent=original.viewport_extent;
};
if(type==0x4001)return finish(size==16?ok:invalid_parameter);
if(type==0x4002 || type==0x4004)return finish(!size?ok:invalid_parameter);
if(type==0x4003)return finish(ok);
if(type==0x4008){
    const unsigned id=flags&0xff,kind=(flags>>8)&0x7f;
    if(id>63 || kind<1 || kind>9 || !size)return finish(invalid_parameter);
    auto& object=active.objects[id];
    const bool continuation=(flags&0x8000)!=0;
    if(continuation && size<4)return finish(invalid_parameter);
    const auto offset=continuation?4U:0U;
    if(!object.expected || object.bytes.size()==object.expected){
        const auto expected=continuation?dword(0):size;
        if(!expected || expected>16*1024*1024)return finish(invalid_parameter);
        object={kind,expected,{}};
    }
    if(object.type!=kind || (continuation && dword(0)!=object.expected) ||
       size-offset>object.expected-object.bytes.size())return finish(invalid_parameter);
    object.bytes.insert(object.bytes.end(),data.begin()+offset,data.end());
    return finish(ok);
}
const auto lookup=[&](std::uint32_t id,unsigned kind)->std::span<const std::uint8_t>{
    const auto object=active.objects.find(id);
    if(object==active.objects.end() || object->second.type!=kind || object->second.expected!=object->second.bytes.size())return {};
    return object->second.bytes;
};
const auto unit_pixels=[&](unsigned unit,unsigned axis)->double{
    constexpr double units[]{1,1,1,72,1,300,25.4};
    if(unit>6)throw std::invalid_argument("EMF+ 單位無效");
    const auto& header=image->second.header;
    return unit<3?1:(axis?header.dpi_y:header.dpi_x)/units[unit];
};
if(type>=SetWorldTransform && type<=SetPageTransform){
    GuiTransform change=gui_identity;
    if(type==SetWorldTransform || type==MultiplyWorldTransform){
        if(size!=24)return finish(invalid_parameter);
        for(unsigned i=0;i<6;++i)change[i]=number(4*i);
    }else if(type==TranslateWorldTransform || type==ScaleWorldTransform){
        if(size!=8)return finish(invalid_parameter);
        if(type==TranslateWorldTransform){change[4]=number(0);change[5]=number(4);}
        else{change[0]=number(0);change[3]=number(4);}
    }else if(type==RotateWorldTransform){
        if(size!=4)return finish(invalid_parameter);
        const auto angle=number(0)*std::acos(-1.0)/180;
        change={std::cos(angle),std::sin(angle),-std::sin(angle),std::cos(angle),0,0};
    }else if(type==SetPageTransform){
        const unsigned unit=flags&0xff;
        if(size!=4 || unit<1 || unit>6 || number(0)<=0)return finish(invalid_parameter);
        active.page={number(0)*unit_pixels(unit,0),number(0)*unit_pixels(unit,1)};
        update_world();return finish(ok);
    }else if(size)return finish(invalid_parameter);
    if(type==SetWorldTransform || type==ResetWorldTransform)active.plus_world=change;
    else active.plus_world=flags&0x2000?gui_multiply(active.plus_world,change):gui_multiply(change,active.plus_world);
    update_world();return finish(ok);
}
if(type==Save || type==BeginContainer || type==BeginContainerNoParams){
    const bool mapped=type==BeginContainer;
    if(size!=(mapped?36U:4U))return finish(invalid_parameter);
    GuiTransform child=gui_identity;
    if(mapped){
        const auto unit=flags&0xff;
        if(unit<2 || unit>6)return finish(invalid_parameter);
        const auto dx=unit_pixels(unit,0)/active.page[0],dy=unit_pixels(unit,1)/active.page[1];
        const auto w=number(24)*dx,h=number(28)*dy;
        if(w==0 || h==0)return finish(invalid_parameter);
        child[0]=number(8)/w;child[3]=number(12)/h;
        child[4]=number(0)-number(16)*dx*child[0];child[5]=number(4)-number(20)*dy*child[3];
    }
    update_world();
    active.saves.push_back({dword(mapped?32:0),type!=Save,active.plus_world,active.destination,active.page,active.base_clip,info,g.smoothing[active.graphics]});
    if(type!=Save){
        const GuiTransform page{active.page[0],0,0,active.page[1],0,0};
        active.destination=gui_multiply(gui_multiply(gui_multiply(child,active.plus_world),page),active.destination);
        active.plus_world=gui_identity;active.page={1,1};
        if(info.clip)active.base_clip=*info.clip;
        update_world();
    }
    return finish(ok);
}
if(type==Restore || type==EndContainer){
    if(size!=4)return finish(invalid_parameter);
    const auto it=std::find_if(active.saves.rbegin(),active.saves.rend(),[&](const auto& save){return save.id==dword(0) && save.container==(type==EndContainer);});
    if(it==active.saves.rend())return finish(invalid_parameter);
    active.plus_world=it->world;active.destination=it->destination;active.page=it->page;
    active.base_clip=it->base_clip;info=it->graphics;g.smoothing[active.graphics]=it->smoothing;
    active.saves.erase(std::prev(it.base()),active.saves.end());
    return finish(ok);
}
update_world();
if(type==ResetClip){
    if(size)return finish(invalid_parameter);
    info.clip=active.base_clip;return finish(ok);
}
if(type==SetClipRect || type==SetClipPath || type==SetClipRegion){
    const unsigned mode=(flags>>8)&15;
    if(size!=(type==SetClipRect?16U:0U) || mode>5)return finish(invalid_parameter);
    GuiRegion region;
    if(type==SetClipRegion)region=region_raster(region_parse(lookup(flags&0xff,4),true),device_of(active.graphics));
    else{
        GdiplusState::Path path;
        if(type==SetClipPath)path=emfplus_path(lookup(flags&0xff,3));
        else add_rectangle(path,number(0),number(4),number(8),number(12));
        region=device_region(active.graphics,std::move(path));
    }
    combine_clip(info.clip,region,mode);
    info.clip=info.clip?gui_region_combine(*info.clip,active.base_clip,1):active.base_clip;
    return finish(ok);
}
if(type==OffsetClip){
    if(size!=8)return finish(invalid_parameter);
    const auto m=device_of(active.graphics);const auto dx=number(0),dy=number(4);
    if(info.clip){
        const std::array delta{std::round(dx*m[0]+dy*m[2]),std::round(dx*m[1]+dy*m[3])};
        auto shifted=*info.clip;
        for(auto& rect:shifted)for(unsigned i=0;i<4;++i)
            rect[i]=static_cast<std::int32_t>(std::clamp(rect[i]+delta[i%2],-1073741824.0,1073741824.0));
        info.clip=gui_region_combine(shifted,active.base_clip,1);
    }
    return finish(ok);
}
if(type==0x401d){
    if(size!=8)return finish(invalid_parameter);
    info.origin_x=std::bit_cast<std::int32_t>(dword(0));info.origin_y=std::bit_cast<std::int32_t>(dword(4));
    return finish(ok);
}
if(type>=SetAntiAliasMode && type<=SetCompositingQuality){
    if(size)return finish(invalid_parameter);
    const auto value=flags&0xff;
    switch(type){
    case SetAntiAliasMode:g.smoothing[active.graphics]=(flags&1)?4:3;break;
    case SetTextRenderingHint:info.text_hint=value;break;
    case SetTextContrast:info.text_contrast=flags&0xfff;break;
    case SetInterpolationMode:info.interpolation=value;break;
    case SetPixelOffsetMode:info.pixel_offset=value;break;
    case SetCompositingMode:info.compositing=value;break;
    case SetCompositingQuality:info.quality=value;break;
    }
    return finish(ok);
}
if(type==0x4009){
    if(size!=4)return finish(invalid_parameter);
    return finish(nested_service(state,memory,"gdiplus.dll","GdipGraphicsClear",{active.graphics,dword(0)}));
}
if(type==0x401a || type==0x401b){
    if(size<24 || dword(4)!=2)return finish(invalid_parameter);
    const auto object=lookup(flags&0xff,5);
    if(object.size()<8 || (emf_get(object,0)&0xfffff000)!=0xdbc01000)return finish(invalid_parameter);
    if(emf_get(object,4)!=1)return finish(not_implemented);
    if(object.size()<28)return finish(invalid_parameter);
    auto attributes=active.attributes;
    if(dword(0)!=UINT32_MAX){
        const auto a=lookup(dword(0),8);
        if(a.size()<24 || emf_get(a,8)>4)return finish(invalid_parameter);
        if(!attributes)attributes.emplace();
        attributes->wrap=emf_get(a,8);attributes->wrap_color=emf_get(a,12);attributes->clamp=emf_get(a,16)!=0;
    }
    const bool points=type==0x401b;
    gdiplus_meta::Coordinates reader{data,points?28U:24U,(flags&0x4000)!=0,points && (flags&0x0800)!=0};
    std::array<std::array<double,2>,3> dst;
    if(points){
        if(dword(24)!=3 || !reader.fits(3,2))return finish(invalid_parameter);
        double x=0,y=0;
        for(auto& p:dst){const auto dx=reader.next(),dy=reader.next();x=reader.relative?x+dx:dx;y=reader.relative?y+dy:dy;p={x,y};}
    }else{
        if(!reader.fits(1,4))return finish(invalid_parameter);
        const auto x=reader.next(),y=reader.next(),w=reader.next(),h=reader.next();dst=rect_points(x,y,w,h);
    }
    const std::array src{number(8),number(12),number(16),number(20)};
    GuestScratch scratch(*this,memory,state);
    const auto pixels=object.subspan(28);
    const auto encoding=emf_get(object,24);
    if(encoding==1){
        const auto output=scratch.allocate(pointer_bits/8);if(!output)return finish(out_of_memory);
        const auto status=decode_bitmap(g,memory,pixels,output,pointer_bits,!g.ignore_profiles,[&](std::size_t n){return scratch.allocate(n);},[](auto){});
        if(status!=ok)return finish(status);
        const auto handle=memory.load(GuestAddress{output},pointer_bits);
        const auto drop=[&](void*){g.bitmaps.erase(handle);};std::unique_ptr<void,decltype(drop)> cleanup{&g,drop};
        return finish(draw_image(active.graphics,g.bitmaps.at(handle),dst,src,attributes?&*attributes:nullptr));
    }
    if(encoding)return finish(invalid_parameter);
    GdiplusState::Bitmap bitmap{};bitmap.width=emf_get(object,8);bitmap.height=emf_get(object,12);bitmap.format=emf_get(object,20);
    bitmap.stride=std::bit_cast<std::int32_t>(emf_get(object,16));
    if(!bitmap.width || !bitmap.height || !gdiplus_pixel::supported(bitmap.format) || !bitmap.stride)return finish(invalid_parameter);
    const auto pitch=static_cast<std::uint64_t>(std::abs(bitmap.stride));
    if(pitch<(std::uint64_t{bitmap.width}*gdiplus_pixel::bits(bitmap.format)+7)/8)return finish(invalid_parameter);
    std::size_t at=0;
    if(gdiplus_pixel::indexed(bitmap.format)){
        const auto colors=emf_get(pixels,4);if(colors>256 || colors>(pixels.size()-8)/4)return finish(invalid_parameter);
        bitmap.palette_flags=emf_get(pixels,0);at=8;
        for(unsigned i=0;i<colors;++i,at+=4)bitmap.palette.push_back(emf_get(pixels,at));
    }
    const auto n=pitch*bitmap.height;if(n>pixels.size()-at)return finish(invalid_parameter);
    const auto buffer=scratch.allocate(n);if(!buffer)return finish(out_of_memory);
    memory.write(GuestAddress{buffer},pixels.subspan(at,n));
    bitmap.scan0=bitmap.stride<0?buffer+pitch*(bitmap.height-1):buffer;
    return finish(draw_image(active.graphics,bitmap,dst,src,attributes?&*attributes:nullptr));
}
const bool rectangles=type==0x400a || type==0x400b;
const bool curve=type==FillClosedCurve || type==DrawClosedCurve || type==DrawCurve;
const bool poly=type==0x400c || type==0x400d || type==DrawBeziers || curve;
const bool ellipse=type==0x400e || type==0x400f,pie=type==0x4010 || type==0x4011,arc=type==0x4012;
const bool stored_path=type==FillPath || type==DrawPath;
if(!rectangles && !poly && !ellipse && !pie && !arc && !stored_path && type!=FillRegion)return finish(not_implemented);
const bool fill=type==0x400a || type==0x400c || type==0x400e || type==0x4010 || type==FillClosedCurve || type==FillPath || type==FillRegion;
const auto brush_from=[](std::span<const std::uint8_t> object,GdiplusBrush& brush)->std::uint32_t{
    if(object.size()<12)return invalid_parameter;
    brush.type=emf_get(object,4);
    if(!brush.type){brush.color=emf_get(object,8);return ok;}
    if(brush.type==1){
        if(object.size()<20)return invalid_parameter;
        brush.hatch=emf_get(object,8);brush.color=emf_get(object,12);brush.back=emf_get(object,16);return ok;
    }
    return not_implemented;
};
GdiplusBrush brush;GdiplusState::Pen pen;std::size_t at=0;
if(fill){
    if(size<4)return finish(invalid_parameter);
    if(flags&0x8000)brush.color=dword(0);
    else if(const auto status=brush_from(lookup(dword(0),1),brush);status!=ok)return finish(status);
    at=4;
}else{
    const auto object=lookup(type==DrawPath?dword(0):flags&0xff,2);
    if(object.size()<20)return finish(invalid_parameter);
    const auto options=emf_get(object,8);pen.unit=emf_get(object,12);pen.width=std::bit_cast<float>(emf_get(object,16));
    if(pen.unit>6 || !std::isfinite(pen.width))return finish(invalid_parameter);
    std::size_t cursor=20;
    const auto word=[&](){const auto value=emf_get(object,cursor);cursor+=4;return value;};
    const auto value=[&]()->double{const auto f=std::bit_cast<float>(word());if(!std::isfinite(f))throw std::invalid_argument("EMF+ 畫筆參數無效");return f;};
    if(options & ~0x7ffU)return finish(not_implemented);
    if(options&1)for(auto& component:pen.transform)component=value();
    if(options&2)pen.start_cap=word();if(options&4)pen.end_cap=word();if(options&8)pen.join=word();
    if(options&16)pen.miter=value();if(options&32)pen.dash=word();if(options&64)pen.dash_cap=word();
    if(options&128)pen.dash_offset=value();
    const auto vector_field=[&](std::vector<double>& target){const auto count=word();if(count>(object.size()-cursor)/4)throw std::invalid_argument("EMF+ 畫筆陣列越界");for(unsigned i=0;i<count;++i)target.push_back(value());};
    if(options&256)vector_field(pen.dashes);
    if(options&512)pen.alignment=word();if(options&1024)vector_field(pen.compound);
    if(const auto status=brush_from(object.subspan(cursor),brush);status!=ok)return finish(status);
    pen.color=brush.color;if(brush.type)pen.fill=std::make_shared<const GdiplusBrush>(brush);
}
if(type==FillRegion){
    if(size!=4)return finish(invalid_parameter);
    const auto matrix=device_of(active.graphics);
    return finish(paint_region(active.graphics,gdiplus_shader(brush,matrix,info.origin_x,info.origin_y),
                               region_raster(region_parse(lookup(flags&0xff,4),true),matrix),1));
}
double tension=0;std::uint32_t first=0,segments=0,count=1;
if(curve){
    tension=number(at);at+=4;
    if(type==DrawCurve){first=dword(at);segments=dword(at+4);at+=8;}
}
if(poly || rectangles){count=dword(at);at+=4;}
double start=0,sweep=0;
if(pie || arc){start=number(at);sweep=number(at+4);at+=8;}
gdiplus_meta::Coordinates reader{data,at,(flags&0x4000)!=0,poly && (flags&0x0800)!=0};
if(!stored_path && (!reader.fits(count,poly?2U:4U) || count>1048576))return finish(invalid_parameter);
GdiplusState::Path path;
if(stored_path){
    if(size!=4)return finish(invalid_parameter);
    path=emfplus_path(lookup(flags&0xff,3));
}else if(poly){
    if(count<((fill || type==DrawClosedCurve)?3U:2U) || (type==DrawBeziers && (count-1)%3))return finish(invalid_parameter);
    if(type==DrawCurve && (!segments || first>=count || segments>=count-first))return finish(invalid_parameter);
    std::vector<std::array<double,2>> knots;if(curve)knots.reserve(count);
    double x=0,y=0;
    for(unsigned i=0;i<count;++i){
        const auto a=reader.next(),b=reader.next();x=reader.relative?x+a:a;y=reader.relative?y+b:b;
        if(curve)knots.push_back({x,y});
        else path.points.push_back({x,y,static_cast<std::uint8_t>(!i?6:type==DrawBeziers?4:2)});
    }
    if(curve)add_beziers(path,cardinal(knots,tension,type!=DrawCurve,first,type==DrawCurve?segments:count));
    if(type==FillClosedCurve)path.fill=(flags>>13)&1;
    if(fill || type==DrawClosedCurve || (type==0x400d && (flags&0x2000)))close_figure(path);
}else for(unsigned i=0;i<count;++i){
    const auto x=reader.next(),y=reader.next(),width=reader.next(),height=reader.next();
    if(rectangles)add_rectangle(path,x,y,width,height);
    else if(ellipse)add_ellipse(path,x,y,width,height);
    else if(pie)add_pie(path,x,y,width,height,start,sweep);
    else add_arc(path,x,y,width,height,start,sweep);
}
GuestScratch temp(*this,memory,state);const auto handle=temp.allocate(1);if(!handle)return finish(out_of_memory);
if(fill)g.brushes.emplace(handle,std::move(brush));else g.pens.emplace(handle,std::move(pen));
const auto discard=[&](void*){if(fill)g.brushes.erase(handle);else g.pens.erase(handle);};
std::unique_ptr<void,decltype(discard)> cleanup{&g,discard};
return finish(render(active.graphics,fill,handle,std::move(path)));
