void MetalGl::gl_make_storage_writable(const std::shared_ptr<GlBuffer>& buffer){
    if(buffer->coherent_owner)return;
    const auto size=buffer->bytes.size();
    const auto page_mask=static_cast<std::size_t>(getpagesize())-1;
    const auto allocated=(size+page_mask)&~page_mask;
    auto lease=reserve_gpu_memory(allocated);
    auto backing=std::make_shared<MemoryBacking>(allocated);
    const auto pages=std::span(backing->data(),backing->size());
    std::ranges::copy(buffer->bytes,pages.begin());
    auto resource=graphics_buffer_alias(backing,pages);
    if(!resource)throw std::bad_alloc{};
    metal_resource(resource).lease=std::move(lease);
    buffer->resource=std::move(resource);
    buffer->coherent_pages=pages;
    buffer->coherent_size=size;
    buffer->coherent_owner=std::move(backing);
    std::vector<std::uint8_t>().swap(buffer->bytes);
}

void MetalGl::gl_wait_storage_write(const std::shared_ptr<GlBuffer>& buffer){
    if(!buffer || !buffer->storage_gpu_written)return;
    wait_resource(buffer->resource);
    buffer->storage_gpu_written=false;
}

std::uint64_t MetalGl::gl_memory_barrier(std::span<const std::uint64_t> args,std::span<std::uint8_t> output){
    const auto mask=static_cast<unsigned>(args[0]);
    const bool region=args.size()>1 && args[1];
    if(!gl_valid_memory_barriers(mask,region)){error(0x501);return 0;}
    if(!mask)return 0;
    // 新的一批命令會在同一 queue 等待前一批，包含尚未送出的 render encoder。
    // 客體非 coherent 映射需在同步後把變更發布到客體位址。
    const bool client=!region && (mask&gl_client_mapped_buffer_barrier);
    flush(client,region?"gl_memory_barrier_region":"gl_memory_barrier");
    if(!client)return 0;
    constexpr auto persistent_read_flags=gl_map_read|gl_map_persistent|gl_map_coherent;
    std::size_t written=0;
    for(auto& [name,buffer]:gl_.buffers){
        buffer->storage_gpu_written=false;
        if(!buffer->storage_mapping_dirty)continue;
        const auto& mapping=buffer->mapping;
        if(mapping && (mapping.flags&persistent_read_flags)==(gl_map_read|gl_map_persistent)){
            if(written+sizeof(name)>output.size())continue;
            std::memcpy(output.data()+written,&name,sizeof(name));
            written+=sizeof(name);
        }
        buffer->storage_mapping_dirty=false;
    }
    return written;
}
