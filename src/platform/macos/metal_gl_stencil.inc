std::optional<MTLStencilOperation> gl_stencil_operation(unsigned value){
    switch(value){case 0x1e00:return MTLStencilOperationKeep;case 0:return MTLStencilOperationZero;case 0x1e01:return MTLStencilOperationReplace;case 0x1e02:return MTLStencilOperationIncrementClamp;case 0x1e03:return MTLStencilOperationDecrementClamp;case 0x150a:return MTLStencilOperationInvert;case 0x8507:return MTLStencilOperationIncrementWrap;case 0x8508:return MTLStencilOperationDecrementWrap;default:return std::nullopt;}
}
void MetalGl::gl_stencil_command(GlOperation op,std::span<const std::uint64_t> args){
    constexpr unsigned front=0x404,back=0x405,both=0x408;
    const auto u=[&](unsigned i){return static_cast<unsigned>(args[i]);};
    const auto compare=[](unsigned func){return func>=0x200 && func<=0x207;};
    const auto set_func=[&](GlStencilFace& state,unsigned func,unsigned ref,unsigned mask){
        state.function=func;
        state.reference=std::bit_cast<std::int32_t>(ref);
        state.read_mask=mask;
    };
    auto& stencil=state_.stencil;
    if(op==GlOperation::ActiveStencilFaceExt){
        if(u(0)!=front && u(0)!=back){error(0x500);return;}
        stencil.extension_back_selected=u(0)==back;
        return;
    }
    if(op==GlOperation::StencilFuncSeparateAti){
        if(!compare(u(0)) || !compare(u(1))){error(0x500);return;}
        set_func(stencil.front,u(0),u(2),u(3));
        set_func(stencil.back,u(1),u(2),u(3));
        return;
    }
    const bool separate=op==GlOperation::StencilFuncSeparate || op==GlOperation::StencilMaskSeparate || op==GlOperation::StencilOpSeparate;
    const auto face=separate?u(0):both;
    if(face!=front && face!=back && face!=both){error(0x500);return;}
    const auto update=[&](auto apply){
        if(!separate && stencil.extension_back_selected){
            apply(stencil.extension_back);
            return;
        }
        if(face!=back)apply(stencil.front);
        if(face!=front)apply(stencil.back);
    };
    const unsigned offset=separate?1:0;
    if(op==GlOperation::StencilFunc || op==GlOperation::StencilFuncSeparate){
        if(!compare(u(offset))){error(0x500);return;}
        update([&](GlStencilFace& state){set_func(state,u(offset),u(offset+1),u(offset+2));});
    }else if(op==GlOperation::StencilMask || op==GlOperation::StencilMaskSeparate){
        update([&](GlStencilFace& state){state.write_mask=u(offset);});
    }else{
        const auto fail=u(offset),depth_fail=u(offset+1),pass=u(offset+2);
        if(!gl_stencil_operation(fail) || !gl_stencil_operation(depth_fail) || !gl_stencil_operation(pass)){error(0x500);return;}
        update([&](GlStencilFace& state){state.fail=fail;state.depth_fail=depth_fail;state.pass=pass;});
    }
}
unsigned MetalGl::gl_stencil_bits(){
    if(!gl_.draw_framebuffer)return 8;
    const auto& attachments=gl_.framebuffers.at(gl_.draw_framebuffer)->attachments;
    const auto attachment=attachments.find(0x8d20);
    if(attachment==attachments.end())return 0;
    const auto& slot=attachment->second;
    id<MTLTexture> texture=slot.texture.native;
    if(slot.renderbuffer)texture=slot.renderbuffer->texture.native;
    else if(const auto current=textures_.find(slot.name);current!=textures_.end())texture=current->second.native;
    if(!texture || slot.level>=texture.mipmapLevelCount)return 0;
    return texture.pixelFormat==MTLPixelFormatStencil8 || texture.pixelFormat==MTLPixelFormatDepth32Float_Stencil8?8:0;
}
std::optional<double> MetalGl::gl_stencil_value(unsigned name){
    const auto& stencil=state_.stencil;
    const auto& active=stencil.extension_back_selected?stencil.extension_back:stencil.front;
    const auto& back=stencil.back;
    const auto ref=[&](const GlStencilFace& face){return std::clamp(face.reference,0,(1<<gl_stencil_bits())-1);};
    switch(name){
    case 0xb91:return stencil.clear;
    case 0xb92:return active.function;
    case 0xb93:return std::bit_cast<std::int32_t>(active.read_mask);
    case 0xb94:return active.fail;
    case 0xb95:return active.depth_fail;
    case 0xb96:return active.pass;
    case 0xb97:return ref(active);
    case 0xb98:return std::bit_cast<std::int32_t>(active.write_mask);
    case 0xd57:return gl_stencil_bits();
    case 0x8800:return back.function;
    case 0x8801:return back.fail;
    case 0x8802:return back.depth_fail;
    case 0x8803:return back.pass;
    case 0x8911:return stencil.extension_back_selected?0x405:0x404;
    case 0x8ca3:return ref(back);
    case 0x8ca4:return std::bit_cast<std::int32_t>(back.read_mask);
    case 0x8ca5:return std::bit_cast<std::int32_t>(back.write_mask);
    default:return std::nullopt;
    }
}
void MetalGl::gl_stencil(MTLDepthStencilDescriptor* depth,bool polygons,bool clearing,unsigned clear_mask){
    if(fixed_targets_set_ && !clearing){
        const auto& s=fixed_stencil_;if(!s[0] || !fixed_depth_.resource || metal_resource(fixed_depth_.resource).texture.pixelFormat!=MTLPixelFormatDepth32Float_Stencil8)return;
        for(unsigned face=0;face<2;++face){const auto at=4+face*4;auto stencil=make_metal_stencil(static_cast<MTLCompareFunction>(s[at]-1),static_cast<MTLStencilOperation>(s[at+1]-1),static_cast<MTLStencilOperation>(s[at+2]-1),static_cast<MTLStencilOperation>(s[at+3]-1),s[2]&255,s[3]&255);if(face)depth.backFaceStencil=stencil;else depth.frontFaceStencil=stencil;}
        return;
    }
    if(clearing?!(clear_mask&0x400):!state_.enabled.contains(0xb90))return;
    const auto convert=[&](const GlStencilFace& face){
        return make_metal_stencil(clearing?MTLCompareFunctionAlways:static_cast<MTLCompareFunction>(face.function-0x200),
            clearing?MTLStencilOperationKeep:*gl_stencil_operation(face.fail),clearing?MTLStencilOperationKeep:*gl_stencil_operation(face.depth_fail),
            clearing?MTLStencilOperationReplace:*gl_stencil_operation(face.pass),face.read_mask&255,face.write_mask&255);
    };
    const auto& stencil=state_.stencil;
    auto front=convert(stencil.front);
    depth.frontFaceStencil=front;
    depth.backFaceStencil=polygons && !clearing?convert(state_.enabled.contains(0x8910)?stencil.extension_back:stencil.back):front;
}
void MetalGl::gl_stencil_references(id<MTLRenderCommandEncoder> encoder,bool polygons,bool clearing){
    const auto& stencil=state_.stencil;
    if(clearing){[encoder setStencilReferenceValue:stencil.clear];return;}
    if(fixed_targets_set_){[encoder setStencilReferenceValue:fixed_stencil_[1]&255];return;}
    const auto ref=[](const GlStencilFace& face){return static_cast<unsigned>(std::clamp(face.reference,0,255));};
    const auto front=ref(stencil.front);
    const auto& back=state_.enabled.contains(0x8910)?stencil.extension_back:stencil.back;
    if(polygons)[encoder setStencilFrontReferenceValue:front backReferenceValue:ref(back)];
    else [encoder setStencilReferenceValue:front];
}
