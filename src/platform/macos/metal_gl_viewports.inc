    unsigned gl_viewport_count() const {
        return [device_ supportsFamily:MTLGPUFamilyApple5] || [device_ supportsFamily:MTLGPUFamilyMac2]?gl_viewport_limit:1;
    }
    void gl_set_viewport_records(unsigned pname,std::span<GlViewportState> viewports,
                                  std::span<const GlViewportValues> records) {
        if(pname!=gl_depth_range){
            for(const auto& value:records)
                if(!std::isfinite(value[0]) || !std::isfinite(value[1]) || !std::isfinite(value[2]) ||
                   !std::isfinite(value[3]) || value[2]<0 || value[3]<0){error(0x501);return;}
        }
        for(unsigned i=0;i<viewports.size();++i){
            const auto& value=records[records.size()==1?0:i];
            auto& viewport=viewports[i];
            if(pname==gl_viewport){
                viewport.box={std::clamp(value[0],gl_viewport_min_origin,gl_viewport_max_origin),
                    std::clamp(value[1],gl_viewport_min_origin,gl_viewport_max_origin),
                    std::min(value[2],gl_viewport_max_size),std::min(value[3],gl_viewport_max_size)};
            }else if(pname==gl_scissor_box){
                for(unsigned j=0;j<4;++j)viewport.scissor[j]=static_cast<int>(value[j]);
            }else{
                for(unsigned j=0;j<2;++j)viewport.depth[j]=std::isnan(value[j])?0.:std::clamp(value[j],0.,1.);
            }
        }
    }
    std::uint64_t gl_set_viewport_state(std::span<const std::uint64_t> args,std::span<const std::uint8_t> data){
        const auto maximum=gl_viewport_count();
        const auto first=static_cast<unsigned>(args[1]),count=static_cast<unsigned>(args[2]);
        if(first>maximum || count>maximum-first){error(0x501);return 0;}
        if(!count)return 1;
        std::array<GlViewportValues,gl_viewport_limit> records;
        const auto size=count*sizeof(records[0]);
        if(data.size()<size)return 0;
        std::memcpy(records.data(),data.data(),size);
        gl_set_viewport_records(static_cast<unsigned>(args[0]),std::span(state_.viewports).subspan(first,count),
                                std::span(records).first(count));
        return 1;
    }
    std::uint64_t gl_get_viewport_state(std::span<const std::uint64_t> args,std::span<std::uint8_t> output){
        const auto pname=static_cast<unsigned>(args[0]),index=static_cast<unsigned>(args[1]);
        if(index>=gl_viewport_count()){error(0x501);return 0;}
        const auto& viewport=state_.viewports[index];
        GlViewportValues values{};
        unsigned count=0;
        switch(pname){
        case gl_viewport:values=viewport.box;count=4;break;
        case gl_scissor_box:std::copy(viewport.scissor.begin(),viewport.scissor.end(),values.begin());count=4;break;
        case gl_depth_range:std::copy(viewport.depth.begin(),viewport.depth.end(),values.begin());count=2;break;
        case gl_scissor_test:values[0]=viewport.scissor_enabled;count=1;break;
        default:error(0x500);return 0;
        }
        if(output.size()<count*sizeof(double))return 0;
        std::memcpy(output.data(),values.data(),count*sizeof(double));
        return count;
    }
    static MTLViewport gl_metal_viewport(const GlViewportState& viewport,NSUInteger height,bool offscreen){
        const auto& box=viewport.box;
        return {box[0],offscreen?box[1]:static_cast<double>(height)-box[1]-box[3],
                box[2]!=0.?box[2]:1.,box[3]!=0.?box[3]:1.,viewport.depth[0],viewport.depth[1]};
    }
    static MTLScissorRect gl_metal_scissor(const GlViewportState& viewport,bool enabled,NSUInteger width,NSUInteger height,bool offscreen){
        if(!enabled)return {0,0,width,height};
        const auto w=static_cast<std::int64_t>(width),h=static_cast<std::int64_t>(height);
        const auto& box=viewport.scissor;
        const auto x=std::clamp<std::int64_t>(box[0],0,w),y=std::clamp<std::int64_t>(box[1],0,h);
        const auto right=std::clamp(static_cast<std::int64_t>(box[0])+box[2],x,w);
        const auto top=std::clamp(static_cast<std::int64_t>(box[1])+box[3],y,h);
        return {static_cast<NSUInteger>(x),static_cast<NSUInteger>(offscreen?y:h-top),
                static_cast<NSUInteger>(right-x),static_cast<NSUInteger>(top-y)};
    }
    void gl_encode_viewports(id<MTLRenderCommandEncoder> encoder,bool indexed,NSUInteger width,NSUInteger height,bool offscreen){
        // 未寫入 viewport 索引的程式使用第 0 組。Metal 直接依著色器輸出選取其餘視區與裁切矩形。
        const auto scissor_for=[&](const GlViewportState& viewport){
            if(viewport.box[2]==0. || viewport.box[3]==0.)return MTLScissorRect{};
            return gl_metal_scissor(viewport,viewport.scissor_enabled,width,height,offscreen);
        };
        const auto count=indexed?gl_viewport_count():1;
        if(count==1){
            const auto& viewport=state_.viewports[0];
            [encoder setViewport:gl_metal_viewport(viewport,height,offscreen)];
            [encoder setScissorRect:scissor_for(viewport)];
            return;
        }
        std::array<MTLViewport,gl_viewport_limit> viewports;
        std::array<MTLScissorRect,gl_viewport_limit> scissors;
        for(unsigned i=0;i<count;++i){
            viewports[i]=gl_metal_viewport(state_.viewports[i],height,offscreen);
            scissors[i]=scissor_for(state_.viewports[i]);
        }
        [encoder setViewports:viewports.data() count:count];
        [encoder setScissorRects:scissors.data() count:count];
    }
