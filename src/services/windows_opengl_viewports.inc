if(operation==GlOperation::SetViewportState){
    if(!c.native->programmable() || c.beginning){error(c,invalid_operation);return finish(0);}
    const auto pname=symbol.starts_with("glViewport")?gl_viewport:symbol.starts_with("glScissor")?gl_scissor_box:gl_depth_range;
    const bool array=symbol.find("Array")!=std::string_view::npos;
    const bool pointer=symbol.find("v")!=std::string_view::npos;
    const bool wide=symbol=="glDepthRangeArrayv" || symbol=="glDepthRangeIndexed";
    const unsigned first=d(0),count=array?d(1):1U;
    if(first>gl_viewport_limit || count>gl_viewport_limit-first){error(c,invalid_value);return finish(0);}
    if(!count)return finish(0);
    const unsigned width=wide?8U:4U,components=pname==gl_depth_range?2U:4U;
    std::array<std::array<double,4>,gl_viewport_limit> records{};
    for(unsigned i=0;i<count;++i)for(unsigned j=0;j<components;++j){
        const auto word=pointer?memory.load(GuestAddress{arg(array?2:1)+(i*components+j)*width},static_cast<std::uint8_t>(width*8)):
            pname==gl_scissor_box?d(j+1):values[j+1];
        if(wide)records[i][j]=std::bit_cast<double>(word);
        else if(pname==gl_scissor_box)records[i][j]=std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(word));
        else records[i][j]=std::bit_cast<float>(static_cast<std::uint32_t>(word));
    }
    const std::array<std::uint64_t,3> command{pname,first,count};
    c.native->execute(operation,command,{reinterpret_cast<const std::uint8_t*>(records.data()),count*sizeof(records[0])});
    return finish(0);
}
