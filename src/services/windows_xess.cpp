#include "x64arm/windows_services.hpp"
#include <algorithm>
#include <atomic>
#include <bit>
#include <functional>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "xess_state.hpp"

namespace x64arm {
// 內建 libxess.dll（Intel XeSS 的公開 D3D12 API）：升頻工作對應 Apple GPU 的 MetalFX 時間性升頻器。
// 裸檔名載入時由內建模組承接；應用程式自帶的 libxess.dll 照常載入，D3D12 升頻入口改由這裡接手，
// 其餘入口（Vulkan、D3D11、非公開）與不是在這裡建立的情境都轉回自帶版本。
// xessD3D12Execute 錄成 D3D12 命令清單回呼，ExecuteCommandLists 重播到該位置時以裝置的 Metal 後端升頻。
// 參考：https://github.com/intel/xess（inc/xess/xess.h、xess_debug.h、xess_d3d12.h）。
namespace {
// xess_result_t。
constexpr std::int32_t xess_success=0,xess_unsupported_device=-1,xess_uninitialized=-3,xess_invalid_argument=-4,xess_invalid_context=-8,xess_unsupported=-10,xess_wrong_call_order=-12;
// xess_init_flags_t：高解析度動態向量、反向深度、曝光紋理、反應遮罩、NDC 動態向量、外部描述元堆積、LDR 輸入、抖動的動態向量、自動曝光。
// 其他位元（剖析、較新版本的提示）不影響結果，與原版一樣接受。
constexpr std::uint32_t flag_high_res_mv=1,flag_inverted_depth=2,flag_exposure_texture=4,flag_responsive_mask=8,flag_ndc_velocity=16,flag_jittered_mv=128,flag_auto_exposure=256;
// 各品質設定的輸出／輸入比例：1.3 起的預設值，以及較早版本（或 xessForceLegacyScaleFactors）的舊值。
double quality_ratio(std::uint32_t quality,bool legacy){
    switch(quality){
        case 100:return 3.0;case 101:return legacy?2.0:2.3;case 102:return legacy?1.7:2.0;case 103:return legacy?1.5:1.7;
        case 104:return legacy?1.3:1.5;case 105:return 1.3;case 106:return 1.0;default:return 0;
    }
}
// 輸入解析度無條件進位。
std::uint32_t input_size(std::uint32_t output,double ratio){return std::max<std::uint32_t>(1,static_cast<std::uint32_t>(std::ceil(output/ratio)));}
}
std::span<const WindowsServiceDescriptor> xess_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"libxess.dll","xessGetVersion",1},{"libxess.dll","xessGetIntelXeFXVersion",2},{"libxess.dll","xessGetProperties",3},{"libxess.dll","xessGetInputResolution",4},{"libxess.dll","xessGetOptimalInputResolution",6},
        {"libxess.dll","xessGetJitterScale",3},{"libxess.dll","xessGetVelocityScale",3},{"libxess.dll","xessSetJitterScale",3},{"libxess.dll","xessSetVelocityScale",3},
        {"libxess.dll","xessDestroyContext",1},{"libxess.dll","xessSetLoggingCallback",3},{"libxess.dll","xessIsOptimalDriver",1},{"libxess.dll","xessSelectNetworkModel",2},
        {"libxess.dll","xessSetContextParameterF",3},{"libxess.dll","xessGetProfilingData",2},{"libxess.dll","xessStartDump",2},
        {"libxess.dll","xessD3D12CreateContext",2},{"libxess.dll","xessD3D12BuildPipelines",4},{"libxess.dll","xessD3D12Init",2},{"libxess.dll","xessD3D12GetInitParams",2},
        {"libxess.dll","xessD3D12Execute",3},{"libxess.dll","xessD3D12GetResourcesToDump",2},
        {"libxess.dll","xessGetExposureMultiplier",2},{"libxess.dll","xessSetExposureMultiplier",2},{"libxess.dll","xessGetMaxResponsiveMaskValue",2},{"libxess.dll","xessSetMaxResponsiveMaskValue",2},
        {"libxess.dll","xessForceLegacyScaleFactors",2},{"libxess.dll","xessGetPipelineBuildStatus",1},{"libxess.dll","xessD3D12GetProfilingData",2},
    };
    return table;
}
std::optional<std::uint32_t> WindowsServices::invoke_xess(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const std::string_view symbol=service.symbol;
    // 診斷：X64ARM_TRACE_XESS=1 於 stderr 列出每次呼叫與結果。
    static const bool trace=[]{const char* value=std::getenv("X64ARM_TRACE_XESS");return value && *value && *value!='0';}();
    const auto finish=[&](std::int32_t value){
        if(trace)std::fprintf(stderr,"[xess] %.*s a0=0x%llx a1=0x%llx -> %d\n",static_cast<int>(symbol.size()),symbol.data(),static_cast<unsigned long long>(arg(0)),
            static_cast<unsigned long long>(service.arguments>1?arg(1):0),value);
        arg.return_to(state,static_cast<std::uint32_t>(value));return std::optional<std::uint32_t>{};};
    if(x86_)return finish(xess_unsupported_device);
    if(!xess_)xess_=std::make_shared<XessState>();
    auto& xess=*xess_;
    const auto load=[&](std::uint64_t at,unsigned bits){return memory.load(GuestAddress{at},static_cast<std::uint8_t>(bits));};
    const auto store=[&](std::uint64_t at,unsigned bits,std::uint64_t value){memory.store(GuestAddress{at},static_cast<std::uint8_t>(bits),value);};
    const auto load_float=[&](std::uint64_t at){const auto bits=static_cast<std::uint32_t>(load(at,32));float value;std::memcpy(&value,&bits,4);return value;};
    const auto store_float=[&](std::uint64_t at,float value){std::uint32_t bits;std::memcpy(&bits,&value,4);store(at,32,bits);};
    // float 參數在 x64 以 XMM1／XMM2 傳入（前四個參數依位置使用浮點暫存器）。
    const auto fp=[&](unsigned i){std::uint32_t word;std::memcpy(&word,state.xmm[i].data(),4);return std::bit_cast<float>(word);};
    // 不是在這裡建立的情境：有自帶元件時原封不動轉跳到原函式（引數、堆疊與返回位址都不變），否則回傳指定結果。
    const auto otherwise=[&](std::int32_t value){
        const auto original=xess.own.original(symbol,load(state.reg(Gpr::Rsp),64));if(!original)return finish(value);
        if(trace)std::fprintf(stderr,"[xess] %.*s -> 自帶元件\n",static_cast<int>(symbol.size()),symbol.data());
        state.rip=GuestAddress{original};return std::optional<std::uint32_t>{};};
    // 回報的版本與倍率世代依應用程式隨附的 libxess.dll；沒有檔案時採已核對的版本。
    if(!xess.version)xess.version=application_file_version(u"libxess.dll").value_or(std::array<std::uint16_t,4>{2,0,2,0});
    const auto& version=*xess.version;
    if(symbol=="xessGetVersion"){if(!arg(0))return finish(xess_invalid_argument);for(unsigned i=0;i<4;++i)store(arg(0)+i*2,16,i<3?version[i]:0);return finish(xess_success);}
    if(symbol=="xessD3D12CreateContext"){
        if(!arg(1))return finish(xess_invalid_argument);
        const auto device=d3d12_device_of(arg(0));if(!device || device!=arg(0)){store(arg(1),64,0);return otherwise(xess_invalid_argument);}
        // 情境記憶體後段放空的 xess_profiling_data_t（幀數、幀陣列、進行中旗標）。
        const auto handle=allocate_heap(memory,64);if(!handle)throw std::bad_alloc();memory.fill(GuestAddress{handle},0,64);
        XessState::Context context;context.device=device;context.history=xess.next_history++;context.legacy_factors=version[0]<1 || (version[0]==1 && version[1]<3);xess.contexts.emplace(handle,context);
        store(arg(1),64,handle);return finish(xess_success);
    }
    const auto found=xess.contexts.find(arg(0));
    if(found==xess.contexts.end())return otherwise(arg(0)?xess_invalid_context:xess_invalid_argument);
    auto& context=found->second;
    if(symbol=="xessDestroyContext"){if(found->second.initialized)game_upscaler_contexts().fetch_sub(1,std::memory_order_acq_rel);release_temporal_upscaler(context.device,context.history);(void)free_heap(memory,arg(0),state);xess.contexts.erase(found);return finish(xess_success);}
    // Intel 平台以外固定回報 0.0.0。
    if(symbol=="xessGetIntelXeFXVersion"){if(!arg(1))return finish(xess_invalid_argument);store(arg(1),64,0);return finish(xess_success);}
    if(symbol=="xessIsOptimalDriver" || symbol=="xessSetLoggingCallback" || symbol=="xessSelectNetworkModel" || symbol=="xessSetContextParameterF")return finish(xess_success);
    if(symbol=="xessD3D12BuildPipelines"){context.built=true;return finish(xess_success);}
    if(symbol=="xessGetPipelineBuildStatus")return finish(context.built && !context.initialized?xess_success:xess_wrong_call_order);
    if(symbol=="xessForceLegacyScaleFactors"){context.legacy_factors=(arg(1)&0xff)!=0;return finish(xess_success);}
    if(symbol=="xessGetProfilingData" || symbol=="xessD3D12GetProfilingData"){if(!arg(1))return finish(xess_invalid_argument);store(arg(1),64,arg(0)+16);return finish(xess_success);}
    if(symbol=="xessD3D12GetResourcesToDump"){if(!arg(1))return finish(xess_invalid_argument);store(arg(1),64,0);return finish(xess_success);}
    if(symbol=="xessStartDump")return finish(arg(1)?xess_unsupported:xess_invalid_argument);
    if(symbol=="xessGetExposureMultiplier" || symbol=="xessGetMaxResponsiveMaskValue"){
        if(!arg(1))return finish(xess_invalid_argument);store_float(arg(1),symbol=="xessGetExposureMultiplier"?context.exposure_multiplier:context.max_responsive_mask);return finish(xess_success);
    }
    if(symbol=="xessSetExposureMultiplier"){const auto value=fp(1);if(!std::isfinite(value) || value<=0)return finish(xess_invalid_argument);context.exposure_multiplier=value;return finish(xess_success);}
    // MetalFX 的反應遮罩沒有上限參數；保留設定供查詢。
    if(symbol=="xessSetMaxResponsiveMaskValue"){const auto value=fp(1);if(!(value>=0 && value<=1))return finish(xess_invalid_argument);context.max_responsive_mask=value;return finish(xess_success);}
    if(symbol=="xessGetJitterScale" || symbol=="xessGetVelocityScale"){
        if(!arg(1) || !arg(2))return finish(xess_invalid_argument);const bool jitter=symbol=="xessGetJitterScale";
        store_float(arg(1),jitter?context.jitter_x:context.velocity_x);store_float(arg(2),jitter?context.jitter_y:context.velocity_y);return finish(xess_success);
    }
    if(symbol=="xessSetJitterScale" || symbol=="xessSetVelocityScale"){
        const auto x=fp(1),y=fp(2);if(!std::isfinite(x) || !std::isfinite(y))return finish(xess_invalid_argument);
        if(symbol=="xessSetJitterScale"){context.jitter_x=x;context.jitter_y=y;}else{context.velocity_x=x;context.velocity_y=y;}return finish(xess_success);
    }
    if(symbol=="xessGetProperties"){
        // xess_properties_t：uint32 描述元數、uint64 緩衝堆積、uint64 紋理堆積。MetalFX 自行管理暫存資源，但原版不會回 0，
        // 應用程式可能直接以這些數值建立堆積，因此回報可建立的最小值。
        if(!arg(1) || !arg(2))return finish(xess_invalid_argument);store(arg(2),32,1);store(arg(2)+4,32,0);store(arg(2)+8,64,65536);store(arg(2)+16,64,65536);return finish(xess_success);
    }
    if(symbol=="xessGetInputResolution" || symbol=="xessGetOptimalInputResolution"){
        // Optimal 版另回報動態解析度的範圍：下限為該品質的最佳值，上限為輸出解析度。
        const bool range=symbol=="xessGetOptimalInputResolution";
        if(!arg(1) || !arg(3) || (range && (!arg(4) || !arg(5))))return finish(xess_invalid_argument);
        const auto ratio=quality_ratio(static_cast<std::uint32_t>(arg(2)),context.legacy_factors);if(ratio<=0)return finish(xess_invalid_argument);
        const auto width=static_cast<std::uint32_t>(load(arg(1),32)),height=static_cast<std::uint32_t>(load(arg(1)+4,32));if(!width || !height)return finish(xess_invalid_argument);
        const auto put=[&](std::uint64_t at,std::uint32_t x,std::uint32_t y){store(at,32,x);store(at+4,32,y);};
        put(arg(3),input_size(width,ratio),input_size(height,ratio));
        if(range){put(arg(4),input_size(width,ratio),input_size(height,ratio));put(arg(5),width,height);}
        return finish(xess_success);
    }
    if(symbol=="xessD3D12Init"){
        // xess_d3d12_init_params_t：outputResolution(0)、qualitySetting(8)、initFlags(12)、兩個節點遮罩(16、20)、暫存堆積與位移(24…56)、管線庫(64)。
        if(!arg(1))return finish(xess_invalid_argument);
        const auto width=static_cast<std::uint32_t>(load(arg(1),32)),height=static_cast<std::uint32_t>(load(arg(1)+4,32)),quality=static_cast<std::uint32_t>(load(arg(1)+8,32)),flags=static_cast<std::uint32_t>(load(arg(1)+12,32));
        if(!width || !height || quality_ratio(quality,false)<=0)return finish(xess_invalid_argument);
        if((flags&flag_high_res_mv) && !graphics_temporal_upscale_motion_options())return finish(xess_unsupported);
        // 第一次初始化成功即視為遊戲啟用 XeSS：內建的補幀與 2 倍放大停用（重新初始化不重複計數）。
        if(!context.initialized)game_upscaler_contexts().fetch_add(1,std::memory_order_acq_rel);
        for(unsigned i=0;i<context.parameters.size();++i)context.parameters[i]=static_cast<std::uint8_t>(load(arg(1)+i,8));
        if(trace)std::fprintf(stderr,"[xess] 初始化 %ux%u 品質 %u 旗標 0x%x\n",width,height,quality,flags);
        context.width=width;context.height=height;context.flags=flags;context.initialized=true;return finish(xess_success);
    }
    if(symbol=="xessD3D12GetInitParams"){
        if(!arg(1))return finish(xess_invalid_argument);if(!context.initialized)return finish(xess_uninitialized);
        memory.write(GuestAddress{arg(1)},context.parameters);return finish(xess_success);
    }
    if(symbol=="xessD3D12Execute"){
        if(!context.initialized)return finish(xess_wrong_call_order);if(!arg(1) || !arg(2))return finish(xess_invalid_argument);
        // xess_d3d12_execute_params_t：六個資源指標(0…40)、jitter(48、52)、exposureScale(56)、resetHistory(60)、輸入尺寸(64、68)、
        // 各輸入與輸出的基準座標(72…119)、外部描述元堆積(120、128)。
        const auto p=arg(2);const auto color=load(p,64),velocity=load(p+8,64),depth=load(p+16,64),exposure=load(p+24,64),mask=load(p+32,64),output=load(p+40,64);
        // 深度只供輸入解析度的動態向量擴張使用；動態向量已是輸出解析度時可以不給。
        if(!color || !velocity || !output || (!depth && !(context.flags&flag_high_res_mv)) || ((context.flags&flag_exposure_texture) && !exposure))return finish(xess_invalid_argument);
        GraphicsTemporalUpscale u;
        const auto origin=[&](std::uint64_t at){return GraphicsTemporalUpscale::Origin{static_cast<std::uint32_t>(load(p+at,32)),static_cast<std::uint32_t>(load(p+at+4,32))};};
        u.color_origin=origin(72);u.motion_origin=origin(80);u.depth_origin=origin(88);u.reactive_origin=origin(96);u.output_origin=origin(112);
        u.input_width=static_cast<std::uint32_t>(load(p+64,32));u.input_height=static_cast<std::uint32_t>(load(p+68,32));u.output_width=context.width;u.output_height=context.height;
        if(!u.input_width || !u.input_height)return finish(xess_invalid_argument);
        u.jitter_x=load_float(p+48)*context.jitter_x;u.jitter_y=load_float(p+52)*context.jitter_y;
        // 曝光依序取自動計算、曝光紋理、exposureScale 其中一項，再乘上曝光倍率；只影響升頻內部，輸出維持輸入的尺度。
        const float exposure_scale=load_float(p+56);const bool scaled=!(context.flags&(flag_auto_exposure|flag_exposure_texture)) && exposure_scale>0 && std::isfinite(exposure_scale);
        u.pre_exposure=1.0F/(context.exposure_multiplier*(scaled?exposure_scale:1.0F));
        u.reset=load(p+60,32)!=0;u.depth_reversed=(context.flags&flag_inverted_depth)!=0;u.auto_exposure=(context.flags&flag_auto_exposure)!=0;u.history=context.history;
        // 動態向量換算成所在解析度（輸入或輸出）的像素：NDC 動態向量的 x 向右為正、y 向上為正。
        u.display_motion=(context.flags&flag_high_res_mv)!=0;u.jittered_motion=(context.flags&flag_jittered_mv)!=0 && graphics_temporal_upscale_motion_options();
        const auto motion_width=static_cast<float>(u.display_motion?u.output_width:u.input_width),motion_height=static_cast<float>(u.display_motion?u.output_height:u.input_height);
        u.motion_scale_x=context.velocity_x*((context.flags&flag_ndc_velocity)?0.5F*motion_width:1.0F);
        u.motion_scale_y=context.velocity_y*((context.flags&flag_ndc_velocity)?-0.5F*motion_height:1.0F);
        const bool use_mask=(context.flags&flag_responsive_mask)!=0 && mask;
        const bool use_exposure=(context.flags&flag_exposure_texture)!=0;
        const bool recorded=d3d12_record(memory,arg(1),[u,color,velocity,depth,exposure,mask,output,use_exposure,use_mask](NativeGraphics& native,const std::function<std::shared_ptr<GraphicsResource>(std::uint64_t)>& resource_of){
            auto upscale=u;upscale.color=GraphicsView{resource_of(color)};upscale.motion=GraphicsView{resource_of(velocity)};if(depth)upscale.depth=GraphicsView{resource_of(depth)};
            upscale.output=GraphicsView{resource_of(output)};if(use_exposure)upscale.exposure=GraphicsView{resource_of(exposure)};if(use_mask)upscale.reactive=GraphicsView{resource_of(mask)};
            game_upscaler_dispatched();
            try{native.graphics_temporal_upscale(upscale);}
            catch(const std::exception& error){static std::atomic<unsigned> reported{0};if(reported.fetch_add(1)<4)std::fprintf(stderr,"[xess] MetalFX 升頻失敗：%s\n",error.what());}
        });
        return finish(recorded?xess_success:xess_invalid_argument);
    }
    return finish(xess_unsupported);
}
}
