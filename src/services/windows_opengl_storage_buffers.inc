if(operation_in({GlOperation::ShaderStorageBlockBinding,GlOperation::MemoryBarrier})){
    if(c.beginning || !c.native->programmable()){error(c,invalid_operation);return finish(0);}
    try{
        if(found->operation==GlOperation::ShaderStorageBlockBinding){
            const std::array<std::uint64_t,3> args{d(0),d(1),d(2)};
            c.native->execute(found->operation,args);
        }else{
            const bool region=symbol=="glMemoryBarrierByRegion";
            const auto mask=d(0);
            if(!gl_valid_memory_barriers(mask,region)){error(c,invalid_value);return finish(0);}
            const std::array<std::uint64_t,2> args{mask,region};
            if(region || !(mask&gl_client_mapped_buffer_barrier)){
                c.native->execute(found->operation,args);
            }else{
                auto& names=c.output_scratch;
                names.resize(gl_max_buffer_objects*sizeof(std::uint32_t));
                const auto bytes=c.native->execute(found->operation,args,{},names);
                for(std::size_t i=0;i+sizeof(std::uint32_t)<=bytes;i+=sizeof(std::uint32_t)){
                    std::uint32_t name;
                    std::memcpy(&name,names.data()+i,sizeof(name));
                    const auto buffer=c.native->buffer_object(name);
                    if(buffer)publish_buffer_read(buffer,0,buffer->contents().size());
                }
            }
        }
    }catch(const std::bad_alloc&){error(c,out_of_memory);}
    return finish(0);
}
