// 一般繪製的編碼：固定功能狀態、頂點緩衝與繪製命令由完整流程與捷徑共用。
// 捷徑（graphics_draw_reuse）用於附件與開啟中的 render encoder 相同、繪製計畫已在快取的繪製：連續繪製大多如此，
// 完整流程每次仍重新解析附件檢視、建立 pass 描述與 40 多欄的附件鍵、查深度狀態與管線的雜湊表，而 Metal 本身的
// 繪製呼叫只占其中一小部分。X64ARM_METAL_DRAW_REUSE=0 關閉；X64ARM_METAL_ALTERNATE=draws:<幀數> 同一輪內交替對照（開＝停用捷徑）。
static bool metal_draw_reuse() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_DRAW_REUSE");return !value || std::string_view(value)!="0";}();
    return enabled && !MetalAlternate::instance().on("draws",false);
}
// 沿用中的 encoder 已設定的固定功能狀態（render_shadow_）：X64ARM_METAL_STATE_SHADOW=0 關閉（每次都設定）。
static bool metal_state_shadow() noexcept {static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_STATE_SHADOW");return !text || std::string_view(text)!="0";}();return value;}
// 不計數的繪製沿用已掛可見度緩衝的 encoder：X64ARM_METAL_VISIBILITY_REUSE=0 關閉。
static bool metal_visibility_reuse() noexcept {static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_VISIBILITY_REUSE");return !text || std::string_view(text)!="0";}();return value;}
static MTLPrimitiveType metal_draw_primitive(unsigned topology){
    switch(topology){
        case 1:return MTLPrimitiveTypePoint;case 2:return MTLPrimitiveTypeLine;case 3:return MTLPrimitiveTypeLineStrip;
        case 4:return MTLPrimitiveTypeTriangle;case 5:return MTLPrimitiveTypeTriangleStrip;default:throw std::invalid_argument("Metal topology 尚未映射");
    }
}
static MetalDepthSpec metal_depth_spec(const GraphicsDraw& d,bool stencil){
    MetalDepthSpec depth;depth.depthCompareFunction=d.depth_state.empty()?MTLCompareFunctionLess:metal_word(d.depth_state,0)?static_cast<MTLCompareFunction>(metal_word(d.depth_state,8)-1):MTLCompareFunctionAlways;depth.depthWriteEnabled=d.depth_state.empty() || (metal_word(d.depth_state,0) && metal_word(d.depth_state,4));
    if(d.depth.flags&1)depth.depthWriteEnabled=NO;
    if(!d.depth.resource){depth.depthCompareFunction=MTLCompareFunctionAlways;depth.depthWriteEnabled=NO;}
    if(d.depth.resource && stencil && !d.depth_state.empty() && metal_word(d.depth_state,12))for(unsigned i=0;i<2;++i){
        const auto off=20+i*16;
        depth.stencil(i!=0,static_cast<MTLCompareFunction>(metal_word(d.depth_state,off+12)-1),static_cast<MTLStencilOperation>(metal_word(d.depth_state,off)-1),static_cast<MTLStencilOperation>(metal_word(d.depth_state,off+4)-1),static_cast<MTLStencilOperation>(metal_word(d.depth_state,off+8)-1),d.depth_state[16],(d.depth.flags&2)?0:d.depth_state[17]);
    }
    return depth;
}
// 繪製計畫的深度狀態：D3D12 的深度設定隨 PSO（計畫的鍵）固定，其餘另比對內容；檢視的唯讀旗標與有無深度附件一併比對。
id<MTLDepthStencilState> MetalGl::plan_depth_state(const MetalFastPipeline& plan,const GraphicsDraw& d,bool stencil){
    const std::uint32_t view=1U|(d.depth.resource?2U:0U)|((d.depth.flags&3U)<<2)|(stencil?16U:0U);
    if(plan.depth && plan.depth_view==view && (d.pipeline_serial || plan.depth_bytes==d.depth_state))return plan.depth;
    auto state=cached_depth_state(metal_depth_spec(d,stencil));
    plan.depth=state;plan.depth_view=view;if(!d.pipeline_serial)plan.depth_bytes=d.depth_state;
    return state;
}
const MetalFastPipeline* MetalGl::fast_plan(const MetalFastPipelineKey& key){
    auto mixed=(key.serial^(key.pixel_serial<<20)^(key.blend_serial<<40)^(key.layout_serial<<10))*0x9E3779B97F4A7C15ULL;
    auto& slot=fast_plan_slots_[static_cast<std::size_t>(mixed>>54)];
    if(slot && slot->first==key)return &slot->second;
    const auto found=fast_pipelines_.find(key);if(found==fast_pipelines_.end())return nullptr;
    slot=&*found;return &found->second;
}
// 沿用中的 encoder 已設定的固定功能狀態：值相同就不重送（合併繪製時大多不變）。新 encoder 一律重設記錄，
// 未設定的項目沿用 Metal 預設值；reused 時前一次繪製的狀態會殘留，沒有指定的項目要設回預設值。
void MetalGl::encode_draw_state(id<MTLRenderCommandEncoder> enc,const GraphicsDraw& d,id<MTLRenderPipelineState> pipeline,id<MTLDepthStencilState> depth,unsigned width,unsigned height,bool reused){
    auto& shadow=render_shadow_;
    if(shadow.pipeline!=pipeline){[enc setRenderPipelineState:pipeline];shadow.pipeline=pipeline;}
    // 停用計數時沿用這個 pass 最後一次計數的位移：pass 以停用收尾時，Metal 會把停用所帶的位移寫成 0；
    // 位移若屬於先前 pass 的查詢（例如固定帶 0），那個查詢的結果就變成「完全被遮住」。沒有計數過的 pass 本來就是停用。
    if(d.visibility){
        if(const std::array<std::uint64_t,2> counting{1,d.visibility_offset};shadow.visibility!=counting){[enc setVisibilityResultMode:MTLVisibilityResultModeCounting offset:d.visibility_offset];shadow.visibility=counting;}
    }else if(shadow.visibility[0]==1){[enc setVisibilityResultMode:MTLVisibilityResultModeDisabled offset:shadow.visibility[1]];shadow.visibility[0]=0;}
    if(shadow.depth!=depth){[enc setDepthStencilState:depth];shadow.depth=depth;}
    if(shadow.stencil!=d.stencil_reference){[enc setStencilReferenceValue:d.stencil_reference];shadow.stencil=d.stencil_reference;}
    if(!shadow.blend || *shadow.blend!=d.blend_factor){[enc setBlendColorRed:d.blend_factor[0] green:d.blend_factor[1] blue:d.blend_factor[2] alpha:d.blend_factor[3]];shadow.blend=d.blend_factor;}
    if(d.viewports.empty()){
        const std::array<float,6> whole{0,0,static_cast<float>(width),static_cast<float>(height),0,1};
        if(!shadow.viewports || shadow.viewports->size()!=1 || shadow.viewports->front()!=whole){
            [enc setViewport:MTLViewport{0,0,static_cast<double>(width),static_cast<double>(height),0,1}];shadow.viewports.emplace(1,whole);
        }
    }else if(!shadow.viewports || *shadow.viewports!=d.viewports){
        std::vector<MTLViewport> list;list.reserve(d.viewports.size());
        for(const auto& v:d.viewports)list.push_back({v[0],v[1],v[2],v[3],v[4],v[5]});
        [enc setViewports:list.data() count:list.size()];shadow.viewports=d.viewports;
    }
    const auto set_cull=[&](MTLCullMode mode){if(shadow.cull!=static_cast<int>(mode)){[enc setCullMode:mode];shadow.cull=static_cast<int>(mode);}};
    const auto set_winding=[&](MTLWinding winding){if(shadow.winding!=static_cast<int>(winding)){[enc setFrontFacingWinding:winding];shadow.winding=static_cast<int>(winding);}};
    const auto set_fill=[&](MTLTriangleFillMode mode){if(shadow.fill!=static_cast<int>(mode)){[enc setTriangleFillMode:mode];shadow.fill=static_cast<int>(mode);}};
    const auto set_bias=[&](float bias,float slope,float clamp){const std::array<float,3> value{bias,slope,clamp};if(!shadow.bias || *shadow.bias!=value){[enc setDepthBias:bias slopeScale:slope clamp:clamp];shadow.bias=value;}};
    const auto set_clip=[&](MTLDepthClipMode mode){if(shadow.clip!=static_cast<int>(mode)){[enc setDepthClipMode:mode];shadow.clip=static_cast<int>(mode);}};
    const auto set_scissor=[&](MTLScissorRect rect){const std::array<NSUInteger,4> value{rect.x,rect.y,rect.width,rect.height};if(!shadow.scissor || *shadow.scissor!=value){[enc setScissorRect:rect];shadow.scissor=value;}};
    if(!d.raster.empty()){
        const auto cull=metal_word(d.raster,4);set_cull(cull==1?MTLCullModeNone:cull==2?MTLCullModeFront:MTLCullModeBack);
        set_winding(metal_word(d.raster,8)?MTLWindingCounterClockwise:MTLWindingClockwise);set_fill(metal_word(d.raster,0)==2?MTLTriangleFillModeLines:MTLTriangleFillModeFill);
        set_bias(static_cast<float>(static_cast<std::int32_t>(metal_word(d.raster,12))),metal_float(d.raster,20),metal_float(d.raster,16));
        set_clip(metal_word(d.raster,24)?MTLDepthClipModeClip:MTLDepthClipModeClamp);
        if(metal_word(d.raster,28) && !d.scissors.empty()){
            const auto r=d.scissors.front();
            const auto x=static_cast<unsigned>(std::clamp(r[0],0,static_cast<int>(width))),y=static_cast<unsigned>(std::clamp(r[1],0,static_cast<int>(height)));
            const auto right=static_cast<unsigned>(std::clamp(r[2],static_cast<int>(x),static_cast<int>(width))),bottom=static_cast<unsigned>(std::clamp(r[3],static_cast<int>(y),static_cast<int>(height)));
            set_scissor(MTLScissorRect{x,y,right-x,bottom-y});
        }else if(reused)set_scissor(MTLScissorRect{0,0,width,height});
    }else{
        set_cull(MTLCullModeBack);set_winding(MTLWindingClockwise);
        if(reused){set_fill(MTLTriangleFillModeFill);set_bias(0,0,0);set_clip(MTLDepthClipModeClip);set_scissor(MTLScissorRect{0,0,width,height});}
    }
}
// 頂點緩衝與頂點階段的著色器綁定共用 Metal buffer 索引，一併經綁定影子（見 BindShadow）比對。
void MetalGl::encode_draw_vertices(id<MTLRenderCommandEncoder> enc,const GraphicsDraw& d,const std::array<int,32>& slots,std::span<const std::array<std::uint32_t,3>> shifted){
    auto* const vertex_shadow=enc==open_render_ && metal_bind_shadow()?&bind_shadow_[0]:nullptr;
    const auto bind_vertex=[&](const std::shared_ptr<GraphicsResource>& resource,std::uint64_t offset,unsigned index){
        auto* e=vertex_shadow && index<vertex_shadow->buffers.size()?&vertex_shadow->buffers[index]:nullptr;
        if(e && resource && e->generation==bind_generation_ && e->source==resource.get()){
            const auto key=bind_key(resource.get(),offset,nullptr,false);
            if(*e==key){++binds_skipped_;return;}
            if(draw_reuse_ && e->moved(key)){[enc setVertexBufferOffset:offset atIndex:index];e->offset=offset;++binds_moved_;return;}
        }
        auto& r=metal_resource(resource);[enc setVertexBuffer:r.buffer offset:offset atIndex:index];graphics_pending_.push_back(resource);
        if(e)*e=bind_key(resource.get(),offset,nullptr,false);++binds_set_;
    };
    for(unsigned i=0;i<32;++i)if(slots[i]>=0){
        const auto& v=d.vertices[i];if(v.resource && v.offset>=v.resource->desc.width)throw std::invalid_argument("頂點 buffer offset 越界");
        // 步進率 0 的逐實例資料固定讀 StartInstanceLocation 那一筆；Metal 常數步進不看 base instance，由 binding offset 補上。
        const bool constant_instance=d.start_instance && v.stride && std::any_of(d.layout.begin(),d.layout.end(),[i](const auto& e){return e.slot==i && e.classification && !e.step;});
        bind_vertex(v.resource,std::uint64_t{v.offset}+(constant_instance?std::uint64_t{d.start_instance}*v.stride:0U),static_cast<unsigned>(slots[i]));
    }
    for(const auto& b:shifted){const auto& v=d.vertices[b[1]];bind_vertex(v.resource,std::uint64_t{v.offset}+b[2],b[0]);}
}
void MetalGl::encode_draw_call(id<MTLRenderCommandEncoder> enc,const GraphicsDraw& d,MTLPrimitiveType primitive){
    if(d.indirect){
        // 參數可能由先前的 GPU 工作寫入；Metal 依資源追蹤排序，不讀回 CPU。
        auto& arguments=metal_resource(d.indirect);
        if(metal_labels())hang_note("indirect-draw",arguments.buffer,d.indirect_offset,d.indexed?5:4);
        // 連續多筆參數共用同一組狀態：每筆各自一次間接繪製（參數由 GPU 決定，實例數 0 的筆數不產生圖元）。
        const auto records=std::max<std::uint32_t>(1,d.indirect_count);indirect_records_+=records;
        if(records>1 && (!d.indirect_stride || std::uint64_t{d.indirect_offset}+std::uint64_t{records-1}*d.indirect_stride+(d.indexed?20U:16U)>arguments.desc.width))
            throw std::invalid_argument("多筆間接繪製參數越界");
        if(d.indexed){auto& r=metal_resource(d.indices);const auto type=d.index_format==57?MTLIndexTypeUInt16:MTLIndexTypeUInt32;
            for(std::uint32_t n=0;n<records;++n)[enc drawIndexedPrimitives:primitive indexType:type indexBuffer:r.buffer indexBufferOffset:d.index_offset indirectBuffer:arguments.buffer indirectBufferOffset:d.indirect_offset+n*d.indirect_stride];
            graphics_pending_.push_back(d.indices);}
        else for(std::uint32_t n=0;n<records;++n)[enc drawPrimitives:primitive indirectBuffer:arguments.buffer indirectBufferOffset:d.indirect_offset+n*d.indirect_stride];
        graphics_pending_.push_back(d.indirect);
    }else if(d.indexed){
        auto& r=metal_resource(d.indices);const auto bpp=d.index_format==57?2U:4U;const auto offset=std::uint64_t{d.index_offset}+std::uint64_t{d.start}*bpp;
        if(offset+std::uint64_t{d.count}*bpp>r.desc.width)throw std::invalid_argument("索引 buffer 越界");
        [enc drawIndexedPrimitives:primitive indexCount:d.count indexType:bpp==2?MTLIndexTypeUInt16:MTLIndexTypeUInt32 indexBuffer:r.buffer indexBufferOffset:offset instanceCount:d.instances baseVertex:d.base_vertex baseInstance:d.start_instance];
        graphics_pending_.push_back(d.indices);
    }else [enc drawPrimitives:primitive vertexStart:d.start vertexCount:d.count instanceCount:d.instances baseInstance:d.start_instance];
}
void MetalGl::finish_draw_timing(const std::array<std::uint64_t,6>& marks){
    if(!marks[0])return;
    const auto end=metal_now_ns();
    for(std::size_t i=0;i<marks.size();++i)draw_time_ns_[i]+=(i+1<marks.size()?marks[i+1]:end)-marks[i];
    ++draw_time_count_;
}
std::array<std::uint32_t,11> MetalGl::OpenTarget::fields(const GraphicsView& v){return {v.format,v.level,v.levels,v.slice,v.slices,v.first,v.count,v.flags&~graphics_view_discarded,v.dimension,v.stride,v.swizzle};}
// 記錄的資源由本批次保留到 encoder 結束，指標相同即同一物件；底層紋理被更換時不符。
bool MetalGl::OpenTarget::matches(const GraphicsView& v)const{
    if(resource!=v.resource.get())return false;
    return !resource || (texture==(__bridge const void*)static_cast<const MetalResource&>(*v.resource).texture && view==fields(v));
}
// 這次繪製的附件與開啟中的 encoder 相符（剛以它建立，或附件鍵已比對相同）：記下供下一筆直接比對。
void MetalGl::remember_open_targets(const GraphicsDraw& d,const MetalPipelineSpec& desc,const MetalPassSpec& pass,unsigned width,unsigned height,unsigned layers){
    // 沒有任何附件，或附加了私有暫存深度的 pass 由其他條件決定，不記。
    if(!d.depth.resource && (pass.depthAttachment.texture || std::none_of(d.targets.begin(),d.targets.end(),[](const auto& view){return bool(view.resource);})))return;
    auto& open=open_targets_;
    const auto record=[](OpenTarget& target,const GraphicsView& v){
        target={};if(!v.resource)return;
        target.resource=v.resource.get();target.texture=(__bridge const void*)metal_resource(v.resource).texture;target.view=OpenTarget::fields(v);
    };
    for(unsigned i=0;i<d.targets.size();++i)record(open.colors[i],d.targets[i]);
    record(open.depth,d.depth);
    open.key={};
    for(unsigned i=0;i<open.key.colors.size();++i)open.key.colors[i]=static_cast<std::uint32_t>(desc.colorAttachments[i].pixelFormat);
    open.key.depth=static_cast<std::uint32_t>(desc.depthAttachmentPixelFormat);open.key.stencil=static_cast<std::uint32_t>(desc.stencilAttachmentPixelFormat);
    open.key.samples=static_cast<std::uint32_t>(desc.sampleCount);
    open.visibility=d.visibility.get();open.visibility_buffer=(__bridge const void*)pass.visibilityResultBuffer;
    open.width=width;open.height=height;open.layers=layers;open.array_length=static_cast<unsigned>(pass.renderTargetArrayLength);open.valid=true;
}
// 條件不符一律回傳 false，此時尚未編碼任何東西，由完整流程處理（含所有寬容處理與錯誤回報）。
bool MetalGl::graphics_draw_reuse(const GraphicsDraw& d,MetalStallScope& phase,std::uint64_t timing_start){
    auto& open=open_targets_;
    if(!open.valid || !open_render_ || d.mesh || d.stages[2].shader || d.stages[3].shader || d.stages[4].shader)return false;
    if(!metal_fast_draw_plan() || !metal_state_shadow() || metal_labels())return false;
    if(!d.pipeline_serial && !(metal_d3d11_fast_pipeline() && d.pipeline_layout_serial && (d.blend.empty() || d.pipeline_blend_serial)))return false;
    // 像素 UAV 的順序、延後的清除由完整流程判斷。
    if(!open_render_uavs_.empty() || clears_due())return false;
    const auto& pixel=d.stages[1];
    for(const auto& view:pixel.unordered)if(view.resource)return false;
    if(!open.depth.matches(d.depth))return false;
    for(unsigned i=0;i<d.targets.size();++i)if(!open.colors[i].matches(d.targets[i]))return false;
    if(d.visibility){if(d.visibility.get()!=open.visibility || (__bridge const void*)metal_resource(d.visibility).buffer!=open.visibility_buffer)return false;}
    else if(open.visibility && !metal_visibility_reuse())return false;
    if(!d.depth.resource && pixel.shader && metal_as<const MetalShader>(*pixel.shader).writes_depth)return false;
    auto& key=open.key;key.serial=d.pipeline_serial;key.layout_serial=key.blend_serial=key.pixel_serial=0;
    if(!key.serial){
        key.serial=metal_as<const MetalShader>(*d.stages[0].shader).serial;key.layout_serial=d.pipeline_layout_serial;key.blend_serial=d.pipeline_blend_serial;
        if(pixel.shader)key.pixel_serial=metal_as<const MetalShader>(*pixel.shader).serial;
    }
    key.topology=d.topology;key.alpha={d.alpha_function,d.alpha_reference};key.strides.fill(0);
    for(const auto& e:d.layout)if(e.slot<key.strides.size())key.strides[e.slot]=d.vertices[e.slot].stride;
    const auto* const plan=fast_plan(key);
    if(!plan || !plan->pipeline || (plan->layered || open.layers>1?std::max(1U,open.layers):0U)!=open.array_length)return false;
    for(unsigned i=0;i<32;++i)if(plan->slots[i]>=0 && !d.vertices[i].resource)return false;
    const auto primitive=metal_draw_primitive(d.topology);
    // 雙來源混色、未綁定的頂點輸入等寬容處理會改用另一份繪製（附件或跨距不同），其原本的組合不會有計畫，不會走到這裡。
    std::array<std::uint64_t,6> marks{timing_start};if(timing_start)marks[1]=metal_now_ns();
    const auto depth=plan_depth_state(*plan,d,open.key.stencil!=static_cast<std::uint32_t>(MTLPixelFormatInvalid));
    if(timing_start)marks[2]=marks[3]=metal_now_ns();
    const auto enc=open_render_;++coalesced_draws_;++reused_draws_;
    phase.next("draw_state");encode_draw_state(enc,d,plan->pipeline,depth,open.width,open.height,true);
    if(timing_start)marks[4]=metal_now_ns();
    phase.next("draw_bind");graphics_bind(enc,nil,d.stages[0],true);graphics_bind(enc,nil,pixel,false);encode_draw_vertices(enc,d,plan->slots,plan->shifted);
    phase.next("draw_emit");if(timing_start)marks[5]=metal_now_ns();
    encode_draw_call(enc,d,primitive);++draws_;++pending_;batch_commit();
    finish_draw_timing(marks);graphics_capture(d);
    return true;
}
