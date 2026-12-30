// 資源層級的最小 LOD（ID3D11DeviceContext::SetResourceMinLOD）。Metal 沒有對應的資源狀態，綁定時換成兩種等價做法：
//   1. 取樣器只與同一個下限的貼圖配對：改用帶下限的取樣器。隱含與指定 LOD 的取樣都精確，貼圖檢視不變。
//   2. 同一個取樣器與不同下限的貼圖配對：改用由下限起算的貼圖檢視。隱含 LOD 以檢視的尺寸計算，整數下限的結果相同；
//      指定 LOD 與 Load 的層級會以檢視起點位移，是 Metal 著色器不改寫時的限制。
// 只有曾設定過非零下限的裝置才會走到這裡（resource_min_lod_used_）。
static float metal_view_min_lod(const GraphicsView& view){
    if(!view.resource || view.resource->desc.dimension==1)return 0;
    const auto& d=view.resource->desc;const auto levels=std::max(1U,d.levels);const auto first=std::min(view.level,levels-1);
    const auto count=view.levels && view.levels<=levels-first?view.levels:levels-first;
    return std::clamp(view.resource->min_lod-static_cast<float>(first),0.0F,static_cast<float>(count-1));
}
MetalGl::StageMinLod MetalGl::stage_min_lod(const GraphicsStage& stage)const{
    StageMinLod result;if(!resource_min_lod_used_)return result;
    std::array<float,128> textures{};bool any=false;
    for(const auto& b:stage.shader->bindings)if(b.type==1 && b.native_slot<textures.size() && b.slot<stage.resources.size()){
        textures[b.native_slot]=metal_view_min_lod(stage.resources[b.slot]);any=any || textures[b.native_slot]>0;
    }
    if(!any)return result;
    std::array<bool,16> seen{};
    for(const auto& [texture,sampler]:metal_sampled_pairs(metal_as<MetalShader>(*stage.shader))){
        if(texture>=textures.size() || sampler>=seen.size())continue;
        if(!seen[sampler]){seen[sampler]=true;result.samplers[sampler]=textures[texture];}
        else if(result.samplers[sampler]!=textures[texture]){result.samplers={};result.shift_views=true;return result;}
    }
    return result;
}
std::shared_ptr<GraphicsSampler> MetalGl::min_lod_sampler(const std::shared_ptr<GraphicsSampler>& sampler,float minimum){
    const auto* native=metal_cast<const MetalSampler>(sampler.get());if(!native || !native->described)return sampler;
    auto state=native->state;const auto lower=std::max(metal_float(state,44),minimum),upper=std::max(metal_float(state,48),lower);
    std::memcpy(state.data()+44,&lower,4);std::memcpy(state.data()+48,&upper,4);return graphics_sampler(state);
}
void MetalGl::graphics_resource_min_lod(const std::shared_ptr<GraphicsResource>& resource,float minimum){
    resource->min_lod=minimum;if(minimum>0)resource_min_lod_used_=true;
}
