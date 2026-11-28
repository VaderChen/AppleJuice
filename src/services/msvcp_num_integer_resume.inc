if(op.kind=="numeric_output_storage"){
    if(returned)return finish(value);
    if(op.count<=GuestMemory::maximum_capacity)op.scratch=allocate_heap(memory,op.count);
    if(!op.scratch){op.allocation_failure=true;return finish(0);}
    const auto base=msvcp_numeric_dispatch::image_address(x86_);
    const auto fn=runtime_.builtin_images.at(base).export_names.at(op.floating?"fput_storage":"iput_storage");
    return callback(base+fn,{op.output,op.scratch},1,false);
}
if(op.kind=="integer_field" || op.kind=="numeric_output_group" || op.kind=="numeric_output_name"){
    const bool name=op.kind=="numeric_output_name";
    const auto ver=op.stream_version;
    if(!returned){
        const auto slot=(ver>=110?5U:3U)+(name?(op.numeric_value.value?2U:1U):0U);
        return callback(ptr(ptr(op.numeric_punct)+slot*l.p),{op.numeric_punct,op.output},1);
    }
    if(returned==2)return finish(value);
    // 回傳值位在客體框架。分組字串在虛擬串流回呼完成以前持續有效。
    const auto [data,size]=hold_numeric_string(op.output,ver,name?op.element:1U);
    if(name){
        const auto base=msvcp_numeric_dispatch::base_image_address(x86_);
        return callback(base+runtime_.builtin_images.at(base).export_names.at("np_bool_name"),{op.output,data,size},2,false);
    }
    const auto base=msvcp_numeric_dispatch::image_address(x86_);
    const auto& methods=runtime_.builtin_images.at(base).export_names;
    if(op.kind=="numeric_output_group")
        return callback(base+methods.at(op.floating?(op.element==1?"fput_group8":"fput_group16"):(op.element==1?"iput_group8":"iput_group16")),{op.output,op.numeric_punct,data,size},2,false);
    const auto bytes=ver==60?size*2:size;
    std::uint64_t window=0;
    if(bytes>32){
        window=allocate_heap(memory,bytes);
        if(!window){op.allocation_failure=true;return finish(0);}
        op.numeric_allocations.push_back(window);
    }
    const auto parse=methods.at(op.element==1?"num_field_parse8":"num_field_parse16");
    return callback(base+parse,{op.output,op.numeric_punct,data,size,window},2,false);
}
