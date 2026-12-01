// 錄製期間沿用 GDI 的 EMF DC。檔案走客體磁碟，IStream 保留到最後一筆資料寫完。
if(service_callback::completed(this,threads_.current,"GdiPlusRecordStream",state))
    return nested_continuation(state,memory,"GdiPlusRecordStream",{});
const auto record_stream=[&](std::uint64_t handle,std::uint64_t output,bool dispose,std::uint32_t initial){
    const auto stream=g.metafiles.at(handle).recording->stream;
    return nested_continuation(state,memory,"GdiPlusRecordStream",[this,service,handle,output,dispose,initial,stream]
        (GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const auto bits=static_cast<std::uint8_t>(x86_?32:64);
        const auto table=m.load(GuestAddress{stream},bits);
        const auto method=[&](unsigned slot){return m.load(GuestAddress{table+slot*(bits/8)},bits);};
        auto status=initial;
        if(output){
            (void)co_await service_callback::call(method(1),{stream});
            gdiplus_->metafiles.at(handle).recording->busy=false;
            m.store(GuestAddress{output},bits,handle);
        }else{
            try{
                if(status==ok){
                    const auto emf=gdiplus_->metafiles.at(handle).emf;
                    // Write 回呼可以進入其他服務，錄製狀態在最後的 Release 以前都維持 busy。
                    const auto bytes=gui_.metafiles.at(emf).bytes;
                    GuestScratch scratch(*this,m,s);
                    const auto buffer=scratch.allocate(std::min<std::size_t>(stream_chunk,bytes.size())),written=scratch.allocate(4);
                    if(!buffer || !written)status=out_of_memory;
                    for(std::size_t at=0;status==ok && at<bytes.size();){
                        const auto part=std::span(bytes).subspan(at,std::min<std::size_t>(stream_chunk,bytes.size()-at));
                        m.write(GuestAddress{buffer},part);m.store(GuestAddress{written},32,0);
                        const auto hr=co_await service_callback::call(method(4),{stream,buffer,part.size(),written});
                        const auto count=m.load(GuestAddress{written},32);
                        if((hr&0x80000000U) || !count || count>part.size())status=generic_error;
                        else at+=count;
                    }
                }
            }catch(const MemoryFault&){status=invalid_parameter;}
            catch(const std::bad_alloc&){status=out_of_memory;}
            (void)co_await service_callback::call(method(2),{stream});
            auto& image=gdiplus_->metafiles.at(handle);
            image.recording.reset();
            if(dispose){gui_.metafiles.erase(image.emf);gdiplus_->metafiles.erase(handle);(void)free_heap(m,handle,s);}
        }
        call.return_to(s,status);co_return std::nullopt;
    });
};
if(symbol.starts_with("GdipRecordMetafile")){
    const bool file=symbol.find("FileName")!=symbol.npos,stream=symbol.find("Stream")!=symbol.npos;
    const unsigned base=(file || stream)?1:0;
    const auto reference=arg(base),output=arg(base+5),frame=arg(base+2),description=arg(base+4);
    const unsigned type=u32(base+1),unit=u32(base+3);
    if(!reference || !output || type<3 || type>5 || (base && !arg(0)) || (frame && (unit<2 || unit>7)))
        return finish(invalid_parameter);
    memory.check(GuestAddress{output},pointer_bits/8,Access::Write);
    if(stream){
        const auto table=memory.load(GuestAddress{arg(0)},pointer_bits);
        for(const auto slot:{1U,2U,4U})if(!memory.load(GuestAddress{table+slot*(pointer_bits/8)},pointer_bits))return finish(invalid_parameter);
    }
    std::array<double,4> dimensions{};
    if(frame){
        for(unsigned i=0;i<4;++i){
            const auto value=static_cast<std::uint32_t>(memory.load(GuestAddress{frame+4*i},32));
            dimensions[i]=symbol.ends_with('I')?static_cast<double>(std::bit_cast<std::int32_t>(value)):std::bit_cast<float>(value);
        }
        if(!std::ranges::all_of(dimensions,[](double v){return std::isfinite(v);}) || dimensions[2]<=0 || dimensions[3]<=0)return finish(invalid_parameter);
    }
    GuestScratch scratch(*this,memory,state);std::uint64_t desc=0;
    if(description){
        auto label=read_utf16(memory,GuestAddress{description});label.push_back(0);
        const auto bytes=utf16_bytes(label);desc=scratch.allocate(bytes.size());
        if(!desc)return finish(out_of_memory);memory.write(GuestAddress{desc},bytes);
    }
    const auto handle=new_handle();if(!handle)return finish(out_of_memory);
    std::uint64_t dc=0;
    const auto abandon=[&](void*){
        if(dc){discard_metafile_recorder(dc);erase_gui_dc(dc);}
        g.metafiles.erase(handle);release_handle(handle);
    };
    std::unique_ptr<void,decltype(abandon)> pending{&g,abandon};
    dc=nested_service(state,memory,"gdi32.dll","CreateEnhMetaFileW",{reference,file?arg(0):0,0,desc});
    if(!dc)return finish(file?generic_error:invalid_parameter);
    auto& recorder=gui_.emf_recorders.at(dc);
    if(frame){
        GuiRect bounds{};
        for(unsigned i=0;i<4;++i){
            const double units[]{0,0,emf_frame_units_per_pixel(recorder,i%2),2540.0/72,2540,2540.0/300,100,1};
            const auto value=std::round((dimensions[i]+(i>=2?dimensions[i-2]:0))*units[unit]);
            if(value<INT32_MIN || value>INT32_MAX)return finish(invalid_parameter);
            bounds[i]=static_cast<std::int32_t>(value);
        }
        recorder.frame=bounds;
    }
    if(type!=3){
        std::array<std::uint32_t,3> caps{};read_gdi_device_caps(reference,88,caps);
        std::vector<std::uint8_t> fields;
        for(auto value:{0xdbc01002U,is_printer_dc(reference)?0U:1U,caps[0],caps[2]})gdiplus_meta::word(fields,value);
        gdiplus_meta::plus_record(recorder,0x4001,type==5?1U:0U,fields);
    }
    auto preview=recorder;emf_finish(preview);
    auto image=gdiplus_meta::emf_image(preview.bytes);
    if(!frame)image.bounds={};
    image.recording=gdiplus_meta::Image::Recording{dc,0,stream?arg(0):0,false,stream};
    g.metafiles.emplace(handle,std::move(image));
    if(!stream)memory.store(GuestAddress{output},pointer_bits,handle);
    (void)pending.release();
    return stream?record_stream(handle,output,false,ok):finish(ok);
}
const auto recording_graphics=g.graphics_state.find(arg(0));
const auto recording_image=recording_graphics!=g.graphics_state.end()?recording_graphics->second.recording:0;
if(symbol=="GdipComment"){
    if(!recording_image || (u32(1) && !arg(2)))return finish(invalid_parameter);
    const auto& image=g.metafiles.at(recording_image);const auto& record=*image.recording;
    if(record.borrowed || record.busy)return finish(object_busy);
    if(u32(1)>16*1024*1024-32)return finish(out_of_memory);
    if(image.header.type==3)return finish(nested_service(state,memory,"gdi32.dll","GdiComment",{record.dc,u32(1),arg(2)})?ok:generic_error);
    std::vector<std::uint8_t> bytes(u32(1));if(!bytes.empty())memory.read(GuestAddress{arg(2)},bytes);
    gdiplus_meta::plus_record(gui_.emf_recorders.at(record.dc),0x4003,0,bytes);
    return finish(ok);
}
if(recording_image && (symbol=="GdipGetDC" || symbol=="GdipReleaseDC")){
    auto& image=g.metafiles.at(recording_image);auto& record=*image.recording;
    if(symbol=="GdipGetDC"){
        if(!arg(1))return finish(invalid_parameter);if(record.borrowed)return finish(object_busy);
        memory.check(GuestAddress{arg(1)},pointer_bits/8,Access::Write);
        if(image.header.type!=3)gdiplus_meta::plus_record(gui_.emf_recorders.at(record.dc),0x4004,0);
        memory.store(GuestAddress{arg(1)},pointer_bits,record.dc);record.borrowed=true;
    }else{
        if(!record.borrowed || arg(1)!=record.dc)return finish(invalid_parameter);
        record.borrowed=false;
    }
    return finish(ok);
}
if(const auto target=g.metafiles.find(recording_image?recording_image:arg(0));target!=g.metafiles.end() && target->second.recording){
    const auto handle=target->first;auto& image=target->second;auto& record=*image.recording;
    if(record.busy)return finish(object_busy);
    if(symbol=="GdipGetImageGraphicsContext"){
        if(!arg(1))return finish(invalid_parameter);if(record.graphics)return finish(object_busy);
        memory.check(GuestAddress{arg(1)},pointer_bits/8,Access::Write);
        const auto graphics=new_handle();if(!graphics)return finish(out_of_memory);
        try{g.graphics.emplace(graphics,record.dc);g.graphics_state[graphics].recording=handle;}
        catch(...){g.graphics.erase(graphics);release_handle(graphics);throw;}
        record.graphics=graphics;memory.store(GuestAddress{arg(1)},pointer_bits,graphics);return finish(ok);
    }
    if(record.borrowed)return finish(object_busy);
    const bool dispose=symbol=="GdipDisposeImage";
    if(dispose || (recording_image && symbol=="GdipDeleteGraphics")){
        if(dispose && record.graphics)return finish(object_busy);
        auto& recorder=gui_.emf_recorders.at(record.dc);
        if(image.header.type!=3)gdiplus_meta::plus_record(recorder,0x4002,0);
        if(!recorder.frame && recorder.bounds){
            GuiRect bounds{};
            for(unsigned i=0;i<4;++i){
                const auto v=std::round((*recorder.bounds)[i]*emf_frame_units_per_pixel(recorder,i%2));
                bounds[i]=static_cast<std::int32_t>(std::clamp(v,static_cast<double>(INT32_MIN),static_cast<double>(INT32_MAX)));
            }
            recorder.frame=bounds;
        }
        const auto closed=nested_service(state,memory,"gdi32.dll","CloseEnhMetaFile",{record.dc});
        if(!closed && gui_.emf_recorders.contains(record.dc)){
            // 保留可重試的錄製狀態，並撤回本次追加的 EMF+ EOF。
            if(image.header.type!=3){recorder.bytes.resize(recorder.bytes.size()-28);--recorder.records;}
            return finish(generic_error);
        }
        if(record.graphics){
            g.graphics.erase(record.graphics);g.graphics_state.erase(record.graphics);
            g.smoothing.erase(record.graphics);g.saved_graphics.erase(record.graphics);release_handle(record.graphics);
        }
        record.graphics=record.dc=0;record.busy=true;image.emf=closed;image.own_emf=closed!=0;
        if(closed){
            const auto metadata=gdiplus_meta::emf_image(gui_.metafiles.at(closed).bytes);
            image.header=metadata.header;image.bounds=metadata.bounds;
        }
        const auto status=closed?ok:generic_error;
        if(record.stream)return record_stream(handle,0,dispose,status);
        image.recording.reset();
        if(dispose){gui_.metafiles.erase(closed);g.metafiles.erase(target);release_handle(handle);}
        return finish(status);
    }
}
