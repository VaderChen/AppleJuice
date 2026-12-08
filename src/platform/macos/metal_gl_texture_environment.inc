// 紋理環境的 scalar／vector／query 共用一份狀態與驗證。
void MetalGl::texture_environment(GlOperation op,std::span<const std::uint64_t> args,std::span<const std::uint8_t> data,std::span<std::uint8_t> output){
    const auto target=static_cast<unsigned>(args[0]),pname=static_cast<unsigned>(args[1]);
    const bool get=op==GlOperation::GetTexEnviv || op==GlOperation::GetTexEnvfv;
    const bool floating=op==GlOperation::TexEnvf || op==GlOperation::TexEnvfv || op==GlOperation::GetTexEnvfv;
    const bool vector=op==GlOperation::TexEnviv || op==GlOperation::TexEnvfv;
    const bool sprite=target==0x8861 && pname==0x8862;
    if(!sprite && (target!=0x2300 || (pname!=0x2200 && pname!=0x2201) || (pname==0x2201 && !get && !vector))){error(0x500);return;}
    auto& environment=state_.environments[gl_.active_texture];const unsigned count=pname==0x2201?4U:1U;
    if(get){
        if(output.size()<count*4){error(0x501);return;}
        const bool clamp=pname==0x2201 && gl_fragment_query_clamp();
        for(unsigned i=0;i<count;++i){float value=sprite?(environment.point_coord_replace?1.F:0.F):
                pname==0x2201?environment.color[i]:static_cast<float>(environment.mode?environment.mode:0x2100);
            if(clamp)value=std::clamp(value,0.F,1.F);
            const auto scaled=pname==0x2201?static_cast<double>(value)*INT32_MAX:static_cast<double>(value);
            const auto integer=std::isnan(scaled)?0.:std::clamp(std::round(scaled),double{INT32_MIN},double{INT32_MAX});
            const auto word=floating?std::bit_cast<unsigned>(value):static_cast<unsigned>(static_cast<std::int32_t>(integer));
            std::memcpy(output.data()+i*4,&word,4);}
        return;
    }
    if(vector && data.size()<count*4){error(0x501);return;}
    std::array<double,4> values{};
    for(unsigned i=0;i<count;++i){const auto word=vector?static_cast<unsigned>(number(data,i*4,0x1405)):static_cast<unsigned>(args[2]);
        values[i]=floating?std::bit_cast<float>(word):std::bit_cast<std::int32_t>(word);}
    if(sprite){
        if(values[0]!=0 && values[0]!=1){error(0x501);return;}
        environment.point_coord_replace=values[0]==1;
    }else if(pname==0x2200){const auto value=values[0];if(value!=0x2100 && value!=0x2101 && value!=0xbe2 && value!=0x1e01 && value!=0x104){error(0x500);return;}environment.mode=static_cast<unsigned>(value);}
    else for(unsigned i=0;i<4;++i)
        environment.color[i]=static_cast<float>(floating?values[i]:std::max(values[i]/INT32_MAX,-1.));
}
