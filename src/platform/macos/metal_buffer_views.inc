#include "metal_structured_read.inc"
// Typed buffer 與原始 MTLBuffer 共用儲存；shader 額外接收 view 範圍，
// 支援未對齊 Metal texture offset 的 D3D FirstElement、越界讀零及 BUFINFO。
void metal_buffer_shader(MetalShader& shader,const char* entry=nullptr){
    if(shader.source.find("x64arm_buffer_views[")==std::string::npos)return;
    if(shader.buffer_views_slot==UINT32_MAX)shader.buffer_views_slot=metal_free_buffers(shader,nullptr,1).front();
    const auto function=metal_function_text(shader.source,entry?entry:shader.stage==5?"computeMain":shader.stage==2?"x64GeometryMain":"xlatMtlMain");
    shader.source.insert(function.begin,"constant uint4* x64arm_buffer_views [[buffer("+std::to_string(shader.buffer_views_slot)+")]]"+(function.parameters.empty()?"":",")+"\n");
    if(shader.source.find("x64arm_structured_read<")!=std::string::npos)
        shader.source.insert(0,metal_structured_read_source);
    if(shader.source.find("x64arm_buffer_read(")!=std::string::npos || shader.source.find("x64arm_buffer_write(")!=std::string::npos)
        shader.source="#ifndef X64ARM_BUFFER_HELPERS\n#define X64ARM_BUFFER_HELPERS\n#include <metal_stdlib>\nusing namespace metal;\n"
            "template<typename T, access A> vec<T,4> x64arm_buffer_read(texture_buffer<T,A> resource, uint4 view, uint index) {\n"
            "    if(index >= view.y) return vec<T,4>(0);\n"
            "    if(view.z == 12) { uint base = (index + view.x) * 3; return vec<T,4>(resource.read(base).x, resource.read(base+1).x, resource.read(base+2).x, T(1)); }\n"
            "    return resource.read(index + view.x);\n}\n"
            "template<typename T, access A> void x64arm_buffer_write(texture_buffer<T,A> resource, uint4 view, uint index, vec<T,4> value) {\n"
            "    if(index < view.y) { if(view.z == 12) { uint base = (index + view.x) * 3; resource.write(vec<T,4>(value.x), base); resource.write(vec<T,4>(value.y), base+1); resource.write(vec<T,4>(value.z), base+2); } else resource.write(value, index + view.x); resource.fence(); }\n}\n"
            // D3D 的 store_uav_typed 永遠寫四分量；來源暫存器在 Metal 可能是較短的宣告（輸入 semantic 常見），轉成 UAV 元素型別後補滿。
            "template<typename T, access A, typename U> void x64arm_buffer_write(texture_buffer<T,A> resource, uint4 view, uint index, vec<U,4> value) { x64arm_buffer_write(resource, view, index, vec<T,4>(value)); }\n"
            "template<typename T, access A, typename U> void x64arm_buffer_write(texture_buffer<T,A> resource, uint4 view, uint index, vec<U,3> value) { x64arm_buffer_write(resource, view, index, vec<T,4>(vec<T,3>(value), T(0))); }\n"
            "template<typename T, access A, typename U> void x64arm_buffer_write(texture_buffer<T,A> resource, uint4 view, uint index, vec<U,2> value) { x64arm_buffer_write(resource, view, index, vec<T,4>(vec<T,2>(value), T(0), T(0))); }\n"
            "template<typename T, access A, typename S, typename = enable_if_t<is_scalar_v<S>>> void x64arm_buffer_write(texture_buffer<T,A> resource, uint4 view, uint index, S value) { x64arm_buffer_write(resource, view, index, vec<T,4>(T(value))); }\n"
            "#endif\n"+shader.source;
}
std::array<std::uint32_t,4> metal_buffer_view_info(const GraphicsView& view){
    if(!view.resource || view.resource->desc.dimension!=1)return {};
    const auto& d=view.resource->desc;
    // 根描述元沒有 stride，也沒有硬體邊界：元素上限以 4 位元組估算（不會小於實際元素數），元素內的欄位位移不設限。
    if(view.stride==graphics_view_stride_unknown){
        if(view.first>d.width)throw std::invalid_argument("緩衝區 view 的起點不合法");
        const auto bytes=view.count?view.count:d.width-view.first;
        return {view.first/4,bytes/4,UINT32_MAX,(view.flags&1)?bytes:bytes/4};
    }
    const auto stride=view.stride?view.stride:d.stride?d.stride:graphics_format_bytes(view.format);
    if(!stride || view.first>d.width)throw std::invalid_argument("緩衝區 view 的 stride／起點不合法");
    const auto count=view.count?view.count:d.width-view.first;
    if(count>d.width-view.first || view.first%stride || count%stride)throw std::invalid_argument("緩衝區 view 範圍不合法");
    return {view.first/stride,count/stride,stride,(view.flags&1)?count:count/stride};
}
// ranged：現代（SM6／5.1）著色器沒有 x64arm_buffer_views，view 的起點與長度直接做進 texture；
// 起點未對齊 Metal texture buffer 要求時退回整段 buffer（與 HLSLcc 路徑相同的 texture）。
// texture buffer 檢視的儲存、快取與危害追蹤模式必須與底層緩衝相同（否則 Metal 回傳 nil）：保留資源的緩衝是 Private，
// 一般緩衝是 Shared。
static MTLResourceOptions metal_buffer_view_options(id<MTLBuffer> buffer){
    return buffer.resourceOptions&(MTLResourceStorageModeMask|MTLResourceCPUCacheModeMask|MTLResourceHazardTrackingModeMask);
}
// meta（非空時）：回報著色器要加上的殘餘元素位移（低 32 位元）與可讀寫的元素數（高 32 位元），供描述元表的型別化緩衝表項使用；
// 此時 first 不必對齊 Metal 的 texture buffer 位移限制（16 位元組），檢視改從對齊後的位移建立。
// shared：著色器確定會套用 *meta（離散型別化緩衝的範圍常數表，種類 15），可用整段緩衝的單一檢視承載所有範圍。
// 描述元表不可設：沒有改寫的著色器直接使用表內的 texture，仍需要逐範圍的檢視。
id<MTLTexture> metal_buffer_texture(const GraphicsView& view,bool ranged=false,std::uint64_t* meta=nullptr,bool shared=false){
    auto& resource=metal_resource(view.resource);
    if(!resource.buffer || resource.desc.stride || (view.flags&1))throw std::invalid_argument("Typed buffer 與 view 類型不符");
    const auto info=metal_buffer_view_info(view);
    const bool rgb32=view.format>=5 && view.format<=8;const auto format=metal_format(rgb32?(view.format<=6?41:view.format==7?42:43):view.format);const auto stride=rgb32?4U:graphics_format_bytes(view.format);
    const auto alignment=[resource.buffer.device minimumTextureBufferAlignmentForPixelFormat:format];
    if(!alignment)throw std::invalid_argument("Metal 不支援此 typed buffer 格式");
    if(meta){
        // 預設（整段檢視）：位移＝first 的元素序號；RGB32 模擬格式沿用原本的索引方式，不加位移也不設上限。
        const std::uint64_t elements=info[1]?info[1]:(resource.desc.width>view.first?(resource.desc.width-view.first)/stride:0);
        *meta=rgb32?UINT64_C(0xffffffff00000000):(elements<<32)|(view.first/stride);
    }
    // 整段檢視：位移與元素數已在 *meta，每幀在環形緩衝換位置的清單不必逐次建立 texture。
    // 超過 texture buffer 寬度上限（Apple GPU 最低 64M 元素）的緩衝才逐範圍建立。
    const bool whole=shared && meta && resource.desc.width/stride<=(UINT64_C(1)<<26);
    if(!whole && meta && ranged && !rgb32 && view.first && (view.first%alignment) && !((view.first%alignment)%stride) && info[1]){
        const std::uint64_t residual=(view.first%alignment)/stride,base=view.first-view.first%alignment,width=info[1]+residual;
        const auto bytes=width*stride;const auto row=((bytes+alignment-1)/alignment)*alignment;
        if(base+row<=resource.buffer.length){
            MTLTextureUsage usage=MTLTextureUsageShaderRead;if(resource.desc.bind&0x80)usage|=MTLTextureUsageShaderWrite;
            *meta=(std::uint64_t{info[1]}<<32)|residual;
            return resource.shader_view((__bridge const void*)resource.buffer,{3,static_cast<std::uint32_t>(format),static_cast<std::uint32_t>(base),static_cast<std::uint32_t>(width),static_cast<std::uint32_t>(row),0},[&]{
                auto descriptor=[MTLTextureDescriptor textureBufferDescriptorWithPixelFormat:format width:width resourceOptions:metal_buffer_view_options(resource.buffer) usage:usage];
                auto texture=[resource.buffer newTextureWithDescriptor:descriptor offset:base bytesPerRow:row];
                if(!texture)throw std::invalid_argument("Metal typed buffer view 建立失敗（未對齊範圍）：格式 "+std::to_string(view.format)+"、位移 "+std::to_string(base)+"、寬 "+std::to_string(width));
                return texture;
            });
        }
    }
    if(!whole && ranged && !rgb32 && view.first && !(view.first%alignment) && info[1]){
        const auto bytes=std::uint64_t{info[1]}*stride;const auto row=((bytes+alignment-1)/alignment)*alignment;
        if(view.first+row<=resource.buffer.length){
            if(meta)*meta=std::uint64_t{info[1]}<<32;
            MTLTextureUsage usage=MTLTextureUsageShaderRead;if(resource.desc.bind&0x80)usage|=MTLTextureUsageShaderWrite;
            return resource.shader_view((__bridge const void*)resource.buffer,{3,static_cast<std::uint32_t>(format),view.first,info[1],static_cast<std::uint32_t>(row),0},[&]{
                auto descriptor=[MTLTextureDescriptor textureBufferDescriptorWithPixelFormat:format width:info[1] resourceOptions:metal_buffer_view_options(resource.buffer) usage:usage];
                auto texture=[resource.buffer newTextureWithDescriptor:descriptor offset:view.first bytesPerRow:row];
                if(!texture)throw std::invalid_argument("Metal typed buffer view 建立失敗（範圍）：格式 "+std::to_string(view.format)+"、位移 "+std::to_string(view.first)+"、寬 "+std::to_string(info[1])+
                    "、每列 "+std::to_string(row)+"、緩衝長度 "+std::to_string(resource.buffer.length)+"、選項 "+std::to_string(resource.buffer.resourceOptions)+"、heap "+std::to_string(resource.buffer.heap?1:0));
                return texture;
            });
        }
    }
    // 診斷（X64ARM_TRACE_METAL_TYPED_FIRST=1）：直接繫結（沒有位移表）的型別化檢視因 first 未對齊而退回整段檢視——著色器會從緩衝開頭讀。
    if(!meta && ranged && view.first){
        static const bool trace=std::getenv("X64ARM_TRACE_METAL_TYPED_FIRST")!=nullptr;static std::atomic<unsigned> printed{0};
        if(trace && printed.fetch_add(1,std::memory_order_relaxed)<40)
            std::fprintf(stderr,"[metal_typed_first] 整段檢視忽略 first=%u（%s）format=%u count=%u width=%u\n",view.first,rgb32?"RGB32":(view.first%alignment)?"未對齊":"其他",view.format,info[1],resource.desc.width);
    }
    const auto row=((std::uint64_t{resource.desc.width}+alignment-1)/alignment)*alignment;
    if(row>resource.buffer.length)throw std::invalid_argument("Metal typed buffer 配置長度不足");
    MTLTextureUsage usage=MTLTextureUsageShaderRead;if(resource.desc.bind&0x80)usage|=MTLTextureUsageShaderWrite;
    // view 範圍由 x64arm_buffer_views 傳入，texture 本身恆為整段 buffer：只依 backing 與格式快取。
    return resource.shader_view((__bridge const void*)resource.buffer,{1,static_cast<std::uint32_t>(format),stride,static_cast<std::uint32_t>(row),0,0},[&]{
        auto descriptor=[MTLTextureDescriptor textureBufferDescriptorWithPixelFormat:format width:resource.desc.width/stride resourceOptions:metal_buffer_view_options(resource.buffer) usage:usage];
        auto texture=[resource.buffer newTextureWithDescriptor:descriptor offset:0 bytesPerRow:row];
        if(!texture)throw std::invalid_argument("Metal typed buffer view 建立失敗：格式 "+std::to_string(view.format)+"、寬 "+std::to_string(resource.desc.width/stride)+"、每列 "+std::to_string(row)+
            "、緩衝長度 "+std::to_string(resource.buffer.length)+"、選項 "+std::to_string(resource.buffer.resourceOptions)+"、heap "+std::to_string(resource.buffer.heap?1:0));
        return texture;
    });
}
