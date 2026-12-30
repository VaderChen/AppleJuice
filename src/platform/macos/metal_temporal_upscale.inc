// 時間性升頻對應 Apple GPU 的 MetalFX 時間性升頻器：輸入（抖動的低解析度色彩、深度、動態向量）與 XeSS 等 API 相同。
// 升頻器帶有跨幀歷史，依呼叫端的歷史編號保存；格式或尺寸改變就重建。
bool MetalGl::graphics_temporal_upscale_supported(){
    if(@available(macOS 13.0,*))return [MTLFXTemporalScalerDescriptor supportsDevice:device_];
    return false;
}
void MetalGl::graphics_temporal_upscale_release(std::uint64_t history){temporal_scalers_.erase(history);}
void MetalGl::graphics_temporal_upscale(const GraphicsTemporalUpscale& u){@autoreleasepool{
    if(@available(macOS 13.0,*)){
        const auto texture=[&](const GraphicsView& view,const char* name)->id<MTLTexture>{
            if(!view.resource)throw std::invalid_argument(std::string("時間性升頻缺少")+name);
            auto& r=metal_resource(view.resource);
            if(!r.texture || r.desc.dimension!=3 || r.desc.samples>1 || view.level || view.slice)throw std::invalid_argument(std::string("時間性升頻的")+name+"必須是單一取樣的 2D 紋理第 0 層");
            graphics_pending_.push_back(view.resource);return r.texture;
        };
        auto color=texture(u.color,"色彩"),motion=texture(u.motion,"動態向量"),output=texture(u.output,"輸出");
        id<MTLTexture> depth=u.depth.resource?texture(u.depth,"深度"):nil;
        id<MTLTexture> exposure=u.exposure.resource?texture(u.exposure,"曝光"):nil;
        const auto covers=[](id<MTLTexture> t,const GraphicsTemporalUpscale::Origin& at,std::uint32_t width,std::uint32_t height){return at.x<=t.width && at.y<=t.height && width<=t.width-at.x && height<=t.height-at.y;};
        if(!u.input_width || !u.input_height || !u.output_width || !u.output_height || !covers(color,u.color_origin,u.input_width,u.input_height) || (depth && !covers(depth,u.depth_origin,u.input_width,u.input_height)) || !covers(output,u.output_origin,u.output_width,u.output_height))
            throw std::invalid_argument("時間性升頻的尺寸超出紋理");
        if(!covers(motion,u.motion_origin,u.display_motion?u.output_width:u.input_width,u.display_motion?u.output_height:u.input_height))throw std::invalid_argument("時間性升頻的動態向量紋理太小");
        if((u.display_motion || u.jittered_motion) && !graphics_temporal_upscale_motion_options())throw std::invalid_argument("此系統不支援這種動態向量");
        id<MTLTexture> reactive=u.reactive.resource?texture(u.reactive,"反應遮罩"):nil;
        if(reactive && !covers(reactive,u.reactive_origin,u.input_width,u.input_height))reactive=nil;
        auto& entry=temporal_scalers_[u.history];
        begin_commands(true,"temporal-upscale");
        if(!depth){
            // 呼叫端沒有深度（動態向量已擴張到輸出解析度）：升頻器仍需要一張，給固定深度。
            auto& flat=entry.staging[5];const NSUInteger width=color.width-u.color_origin.x,height=color.height-u.color_origin.y;
            if(!flat || flat.width!=width || flat.height!=height){
                auto descriptor=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatDepth16Unorm width:width height:height mipmapped:NO];
                descriptor.usage=MTLTextureUsageShaderRead|MTLTextureUsageRenderTarget;descriptor.storageMode=MTLStorageModePrivate;flat=[device_ newTextureWithDescriptor:descriptor];
                if(!flat)throw std::bad_alloc{};
                auto pass=[MTLRenderPassDescriptor renderPassDescriptor];pass.depthAttachment.texture=flat;pass.depthAttachment.loadAction=MTLLoadActionClear;pass.depthAttachment.storeAction=MTLStoreActionStore;pass.depthAttachment.clearDepth=0.5;
                auto encoder=[commands_ renderCommandEncoderWithDescriptor:pass];MetalEncoderScope scope{encoder};scope.end();
            }
            depth=flat;
        }
        // 遮罩可能只在部分幀提供：出現過就保留該能力，缺席的幀不綁定，避免反覆重建而失去歷史。
        const auto mask_format=reactive?reactive.pixelFormat:entry.mask;
        std::ostringstream key;key<<color.pixelFormat<<':'<<depth.pixelFormat<<':'<<motion.pixelFormat<<':'<<output.pixelFormat<<':'<<u.output_width<<'x'<<u.output_height<<':'<<u.auto_exposure<<u.display_motion<<u.jittered_motion<<':'<<mask_format;
        // 動態解析度：輸入尺寸第一次改變時改建可變輸入的升頻器（以輸入紋理大小為上限），之後只更新內容範圍並沿用歷史。
        const bool resized=entry.scaler && (entry.dynamic?u.input_width>entry.width || u.input_height>entry.height:u.input_width!=entry.width || u.input_height!=entry.height);
        bool created_now=false;
        if(!entry.scaler || entry.key!=key.str() || resized){
            const bool dynamic=entry.scaler && entry.key==key.str() && resized;
            auto descriptor=[MTLFXTemporalScalerDescriptor new];
            const auto width=dynamic?std::max<std::uint32_t>(u.input_width,std::min<std::uint32_t>(static_cast<std::uint32_t>(color.width)-u.color_origin.x,u.output_width)):u.input_width;
            const auto height=dynamic?std::max<std::uint32_t>(u.input_height,std::min<std::uint32_t>(static_cast<std::uint32_t>(color.height)-u.color_origin.y,u.output_height)):u.input_height;
            descriptor.colorTextureFormat=color.pixelFormat;descriptor.depthTextureFormat=depth.pixelFormat;descriptor.motionTextureFormat=motion.pixelFormat;descriptor.outputTextureFormat=output.pixelFormat;
            descriptor.inputWidth=width;descriptor.inputHeight=height;descriptor.outputWidth=u.output_width;descriptor.outputHeight=u.output_height;
            descriptor.autoExposureEnabled=u.auto_exposure;descriptor.inputContentPropertiesEnabled=dynamic;
            if(dynamic)if(@available(macOS 14.0,*)){descriptor.inputContentMinScale=[MTLFXTemporalScalerDescriptor supportedInputContentMinScaleForDevice:device_];descriptor.inputContentMaxScale=[MTLFXTemporalScalerDescriptor supportedInputContentMaxScaleForDevice:device_];}
            if(mask_format!=MTLPixelFormatInvalid)if(@available(macOS 14.4,*)){descriptor.reactiveMaskTextureEnabled=YES;descriptor.reactiveMaskTextureFormat=mask_format;}
            if(@available(macOS 27.0,*)){descriptor.outputResolutionMotionVectorsEnabled=u.display_motion;descriptor.jitteredMotionVectorsEnabled=u.jittered_motion;}
            id<MTLFXTemporalScaler> created=[descriptor newTemporalScalerWithDevice:device_];
            if(!created)throw std::invalid_argument("MetalFX 不支援這組時間性升頻格式："+key.str());
            entry.scaler=created;entry.key=key.str();entry.width=width;entry.height=height;entry.dynamic=dynamic;entry.mask=mask_format;created_now=true;
        }
        id<MTLFXTemporalScaler> scaler=entry.scaler;
        const auto depth_origin=u.depth.resource?u.depth_origin:GraphicsTemporalUpscale::Origin{};
        // 紋理用途不涵蓋升頻器要求（例如輸出只有 UAV 用途）或使用範圍不從原點開始時，經同格式的暫存紋理以 blit 複製進出；
        // 暫存紋理依用途與尺寸重用。
        const auto staging=[&](id<MTLTexture> source,MTLTextureUsage usage,unsigned index,const GraphicsTemporalUpscale::Origin& at)->id<MTLTexture>{
            if((source.usage&usage)==usage && !at.x && !at.y)return source;
            const auto width=source.width-at.x,height=source.height-at.y;
            auto& slot=entry.staging[index];
            if(!slot || slot.width!=width || slot.height!=height || slot.pixelFormat!=source.pixelFormat || (slot.usage&usage)!=usage){
                auto descriptor=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:source.pixelFormat width:width height:height mipmapped:NO];
                descriptor.usage=usage;descriptor.storageMode=MTLStorageModePrivate;slot=[device_ newTextureWithDescriptor:descriptor];
                if(!slot)throw std::bad_alloc{};
            }
            return slot;
        };
        const auto copy=[&](id<MTLTexture> from,const GraphicsTemporalUpscale::Origin& at,id<MTLTexture> to,const GraphicsTemporalUpscale::Origin& target,NSUInteger width,NSUInteger height){
            if(from==to)return;
            auto blit=[commands_ blitCommandEncoder];MetalEncoderScope blit_scope{blit};
            [blit copyFromTexture:from sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(at.x,at.y,0) sourceSize:MTLSizeMake(width,height,1) toTexture:to destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(target.x,target.y,0)];
            blit_scope.end();
        };
        const auto copy_in=[&](id<MTLTexture> from,const GraphicsTemporalUpscale::Origin& at,id<MTLTexture> to){copy(from,at,to,{},to.width,to.height);};
        auto color_in=staging(color,scaler.colorTextureUsage,0,u.color_origin),depth_in=staging(depth,scaler.depthTextureUsage,1,depth_origin),motion_in=staging(motion,scaler.motionTextureUsage,2,u.motion_origin),output_to=staging(output,scaler.outputTextureUsage,3,u.output_origin);
        copy_in(color,u.color_origin,color_in);copy_in(depth,depth_origin,depth_in);copy_in(motion,u.motion_origin,motion_in);
        scaler.colorTexture=color_in;scaler.depthTexture=depth_in;scaler.motionTexture=motion_in;scaler.outputTexture=output_to;scaler.exposureTexture=exposure;
        if(entry.dynamic){scaler.inputContentWidth=u.input_width;scaler.inputContentHeight=u.input_height;}
        if(entry.mask!=MTLPixelFormatInvalid)if(@available(macOS 14.4,*)){
            auto mask_in=reactive?staging(reactive,MTLTextureUsageShaderRead,4,u.reactive_origin):nil;
            if(mask_in)copy_in(reactive,u.reactive_origin,mask_in);
            scaler.reactiveMaskTexture=mask_in;
        }
        scaler.jitterOffsetX=u.jitter_x;scaler.jitterOffsetY=u.jitter_y;scaler.motionVectorScaleX=u.motion_scale_x;scaler.motionVectorScaleY=u.motion_scale_y;
        scaler.preExposure=u.pre_exposure;scaler.reset=u.reset || created_now;scaler.depthReversed=u.depth_reversed;
        // 升頻器自行建立 encoder，不經 MetalEncoderScope；描述元表寫入的輸入與後續讀取的輸出要靠同一條 fence 串接。
        scaler.fence=metal_encoder_chain;
        [scaler encodeToCommandBuffer:commands_];
        copy(output_to,{},output,u.output_origin,u.output_width,u.output_height);
        return;
    }
    throw std::runtime_error("此系統沒有 MetalFX 時間性升頻");
}}
