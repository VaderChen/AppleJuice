// 列舉與一般 DrawImage 共用同一個映射、裁切、物件表和 DC 生命期。
if((symbol.starts_with("GdipEnumerateMetafile") || symbol.starts_with("GdipDrawImage")) &&
   service_callback::completed(this,threads_.current,"GdiPlusMetafile",state))
    return nested_continuation(state,memory,"GdiPlusMetafile",{});
const auto replay_metafile=[&](std::uint64_t graphics,std::uint64_t metafile,const std::array<std::array<double,2>,3>& dest,
                                const std::array<double,4>& source,const GdiplusImageAttributes* attributes,
                                std::uint64_t callback,std::uint64_t abort,std::uint64_t user){
    const auto image=g.metafiles.find(metafile);
    const auto target=g.graphics.find(graphics);
    if(image==g.metafiles.end() || target==g.graphics.end())return finish(invalid_parameter);
    if(g.playing.contains(metafile) || image->second.recording)return finish(object_busy);
    if(!std::ranges::all_of(source,[](double value){return std::isfinite(value);}) || source[2]==0 || source[3]==0)
        return finish(invalid_parameter);
    const auto x=dest[0][0],y=dest[0][1];
    const auto ux=dest[1][0]-x,uy=dest[1][1]-y,vx=dest[2][0]-x,vy=dest[2][1]-y;
    GuiTransform local{ux/source[2],uy/source[2],vx/source[3],vy/source[3],x,y};
    local[4]-=source[0]*local[0]+source[1]*local[2];
    local[5]-=source[0]*local[1]+source[1]*local[3];
    if(!std::ranges::all_of(local,[](double value){return std::isfinite(value);}) || ux*vy==uy*vx)return finish(invalid_parameter);
    const auto mapping=gui_multiply(local,device_of(graphics));
    GdiplusState::Path boundary;
    add_rectangle(boundary,source[0],source[1],source[2],source[3]);
    transform_path(boundary,mapping);
    auto clip=native_path_region(gui_flatten_path(boundary.points),2);
    const auto& current=g.graphics_state.at(graphics);
    if(current.clip)clip=gui_region_combine(clip,*current.clip,1);
    const auto dc=target->second;
    const auto& target_dc=gui_.contexts.at(dc);
    if(target_dc.clipped)clip=gui_region_combine(clip,gui_region_combine(GuiRegion{target_dc.clip},target_dc.excluded,4),1);
    const bool wmf=static_cast<bool>(image->second.wmf_bytes);
    const auto enhanced=gui_.metafiles.find(image->second.emf);
    if(enhanced==gui_.metafiles.end())return finish(invalid_parameter);
    const bool plus=image->second.header.type>=4;
    const auto emf=image->second.emf;
    const auto bytes=wmf?image->second.wmf_bytes:std::make_shared<const std::vector<std::uint8_t>>(enhanced->second.bytes);
    auto records=gdiplus_meta::records(*bytes,wmf);
    const auto colors=attributes?std::optional{*attributes}:std::nullopt;
    return nested_continuation(state,memory,"GdiPlusMetafile",[this,service,graphics,metafile,dc,callback,abort,user,local,mapping,colors,
        clip=std::move(clip),wmf,plus,emf,bytes,records=std::move(records)](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);
        const auto done=[&](unsigned value){call.return_to(s,value);return std::optional<std::uint32_t>{};};
        const unsigned unit=x86_?4:8;
        const auto handles=wmf?static_cast<unsigned>(wmf_word(*bytes,10)):std::max(1U,emf_get(*bytes,56)&0xffff);
        GuestScratch storage(*this,m,s);
        const auto size=std::max(handles,1U)*unit;
        const auto table=storage.allocate(size),data=storage.allocate(bytes->size());
        if(!table || !data)co_return done(out_of_memory);
        m.fill(GuestAddress{table},0,size);m.write(GuestAddress{data},*bytes);
        if(!metafile_playback_)metafile_playback_=std::make_shared<MetafileState>();
        auto& gs=*gdiplus_;auto original_graphics=gs.graphics_state.at(graphics);
        const auto original_smoothing=gs.smoothing[graphics];
        auto original_dc=gui_.contexts.at(dc);
        auto saved_wmf=wmf?gui_.saved_contexts[dc]:std::vector<GuiDc>{};
        if(wmf){
            metafile_playback_->windows_enumerations.emplace(table,MetafileState::WindowsEnumeration{dc,handles,windows_metafile_selection(s,m,dc)});
        }else{
            MetafileState::Enumeration op;
            op.dc=dc;op.count=handles;op.mapping=mapping;op.original=original_dc;op.saved=gui_.saved_contexts[dc];
            metafile_playback_->enumerations.emplace(table,std::move(op));
            m.store(GuestAddress{table},x86_?32:64,emf);
        }
        const auto restore=[&](void*){
            finish_metafile_enumeration(s,m,table);
            if(wmf && gui_.contexts.contains(dc)){gui_.contexts.at(dc)=std::move(original_dc);gui_.saved_contexts[dc]=std::move(saved_wmf);}
            auto& current_state=*gdiplus_;
            if(current_state.graphics.contains(graphics)){
                current_state.graphics_state.at(graphics)=std::move(original_graphics);
                current_state.smoothing[graphics]=original_smoothing;
            }
            current_state.playing.erase(metafile);
        };
        std::unique_ptr<void,decltype(restore)> scope{&gs,restore};
        auto& active=gs.playing[metafile];
        active.dc=dc;active.table=table;active.graphics=graphics;active.handles=handles;active.wmf=wmf;active.plus=plus;
        active.destination=gui_multiply(local,original_graphics.world);
        active.base_clip=clip;
        active.attributes=colors;
        auto& context=gui_.contexts.at(dc);
        context.clipped=true;context.clip=gui_region_bounds(clip);context.excluded=gui_region_combine(GuiRegion{context.clip},clip,4);
        if(wmf){context.graphics_mode=2;context.map_mode=1;context.window_origin=context.viewport_origin={0,0};context.world=mapping;}
        gs.graphics_state.at(graphics).clip=clip;
        for(const auto& record:records){
            const auto payload=record.size?data+record.offset:0;
            if(callback){
                if(!co_await service_callback::call(callback,{record.type,record.flags,record.size,payload,user}))break;
            }else{
                if(abort && co_await service_callback::call(abort,{user}))co_return done(9); // Aborted
                const auto status=nested_service(s,m,"gdiplus.dll","GdipPlayMetafileRecord",
                                                 {metafile,record.type,record.flags,record.size,payload});
                if(status!=ok)co_return done(static_cast<unsigned>(status));
            }
        }
        co_return done(ok);
    });
};
if(symbol.starts_with("GdipEnumerateMetafile")){
    const auto graphics=arg(0),metafile=arg(1);
    const auto image=g.metafiles.find(metafile);
    if(image==g.metafiles.end() || !g.graphics.contains(graphics) || !arg(2))return finish(invalid_parameter);
    const bool points=symbol.find("DestPoints")!=symbol.npos;
    const bool rect=symbol.find("DestRect")!=symbol.npos;
    const bool cropped=symbol.find("SrcRect")!=symbol.npos;
    const bool integer=symbol.ends_with('I');
    const unsigned source_arg=points?4:3,callback_arg=source_arg+(cropped?2:0);
    const auto callback=arg(callback_arg),attributes=arg(callback_arg+2);
    if(!callback || (points && u32(3)!=3))return finish(invalid_parameter);
    std::array<double,4> source;
    std::ranges::copy(image->second.bounds,source.begin());
    if(cropped){
        if(!arg(source_arg))return finish(invalid_parameter);
        source=source_pixels(image->second.header,rect_array(arg(source_arg),1,integer)[0],u32(source_arg+1));
    }
    std::array<std::array<double,2>,3> dest;
    if(points){
        const auto p=point_array(arg(2),3,integer);dest={p[0],p[1],p[2]};
    }else if(rect){
        const auto r=rect_array(arg(2),1,integer)[0];dest=rect_points(r[0],r[1],r[2],r[3]);
    }else{
        const auto p=point_array(arg(2),1,integer)[0];
        const auto size=physical_size(graphics,image->second.header,source[2],source[3]);
        dest=rect_points(p[0],p[1],size[0],size[1]);
    }
    return replay_metafile(graphics,metafile,dest,source,attributes?&attributes_of(attributes):nullptr,callback,0,arg(callback_arg+1));
}
if(symbol=="GdipPlayMetafileRecord"){
    const auto image=g.metafiles.find(arg(0));
    if(image==g.metafiles.end() || (u32(3) && !arg(4)))return finish(invalid_parameter);
    const auto found=g.playing.find(arg(0));
    if(found==g.playing.end())return finish(wrong_state);
    auto& active=found->second;
    const auto type=u32(1),flags=u32(2),size=u32(3);
    if(size>16*1024*1024)return finish(invalid_parameter);
    if(auto target=g.image_graphics.find(active.graphics);target!=g.image_graphics.end())target->second.dirty=true;
    // Win32 GDI 在普通 32bpp DIB 清除保留位元組。重播到 GpBitmap 時向量覆蓋的像素應是不透明的，
    // 點陣記錄本身的 alpha 則繼續由同一個硬體表面合成。
    const auto play_gdi=[&](auto draw,bool bitmap_record){
        std::shared_ptr<RasterSurface> target;
        if(!bitmap_record && g.image_graphics.contains(active.graphics))target=raster_surface(memory,active.dc);
        if(target)target->set_dib_alpha(false);
        const auto reset=[&](void*){if(target)target->set_dib_alpha(true);};
        std::unique_ptr<void,decltype(reset)> scope{target.get(),reset};
        return draw();
    };
    if(type>=0x10000U && type<=0x1ffffU){
        if(!active.wmf || (size&1U))return finish(invalid_parameter);
        std::vector<std::uint8_t> record(6+size);
        emf_put(record,0,3+size/2);record[4]=static_cast<std::uint8_t>(type);record[5]=static_cast<std::uint8_t>(type>>8);
        if(size)memory.read(GuestAddress{arg(4)},std::span(record).subspan(6));
        if(type==0x10000)return finish(ok);
        return finish(play_gdi([&]{return play_windows_metafile_record(state,memory,active.dc,active.table,active.handles,record);},false)?ok:generic_error);
    }
    if(type<0x4000){
        if(active.wmf || !type || (size&3U))return finish(invalid_parameter);
        if(active.plus && !active.gdi_section)return finish(ok);
        GuestScratch scratch(*this,memory,state);
        const auto record=scratch.allocate(8+size);if(!record)return finish(out_of_memory);
        memory.store(GuestAddress{record},32,type);memory.store(GuestAddress{record+4},32,size+8);
        if(size)memory.move(GuestAddress{record+8},GuestAddress{arg(4)},size);
        return finish(play_gdi([&]{return nested_service(state,memory,"gdi32.dll","PlayEnhMetaFileRecord",{active.dc,active.table,record,active.handles});},
                               type==81 || type==114)?ok:generic_error);
    }
    if(!active.plus)return finish(invalid_parameter);
    active.gdi_section=type==0x4004;
#include "gdiplus_emfplus_play.inc"
}
