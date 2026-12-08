// 映射持有可回收的客體位址，綁定不同目標或共用 context 時仍屬於同一個緩衝物件。
if(operation_in({GlOperation::MapBuffer,GlOperation::MapBufferRange,GlOperation::UnmapBuffer,
                 GlOperation::FlushMappedBufferRange,GlOperation::GetBufferPointerv})){
    const auto operation=found->operation;
    const auto reference=d(0);
    const auto selector=buffer_selector();
    if(operation==GlOperation::GetBufferPointerv && d(1)!=0x88bd){error(c,invalid_enum);return finish(0);}
    try{
        const auto buffer=get_buffer(selector,reference);
        if(!buffer)return finish(0);
        auto& mapping=buffer->mapping;
        if(operation==GlOperation::GetBufferPointerv){
            memory.store(GuestAddress{arg(2)},win32_gl?32:64,mapping.address);
            return finish(0);
        }
        if(operation==GlOperation::MapBuffer || operation==GlOperation::MapBufferRange){
            const bool ranged=operation==GlOperation::MapBufferRange;
            const auto legacy_access=d(1);
            if(!ranged && (legacy_access<0x88b8 || legacy_access>0x88ba)){
                error(c,invalid_enum);return finish(0);
            }
            const auto offset=ranged?gl_size(1):0;
            const auto length=ranged?gl_size(2):static_cast<std::int64_t>(buffer->contents().size());
            const auto flags=ranged?d(3):legacy_access-0x88b7U;
            const auto rw=flags&(gl_map_read|gl_map_write);
            const auto invalidation=gl_map_invalidate_range|gl_map_invalidate_buffer;
            const auto size=static_cast<std::int64_t>(buffer->contents().size());
            if(offset<0 || length<0 || offset>size || length>size-offset || (flags&~0xffU)){
                error(c,invalid_value);return finish(0);
            }
            if(mapping || !rw || (ranged && !length) ||
                ((flags&gl_map_coherent) && !(flags&gl_map_persistent)) ||
                ((flags&(gl_map_persistent|gl_map_coherent)) && !buffer->immutable) ||
                (buffer->immutable && (flags&(gl_map_read|gl_map_write|gl_map_persistent|gl_map_coherent)&~buffer->storage_flags)) ||
                ((flags&gl_map_read) && (flags&(invalidation|gl_map_unsynchronized))) ||
                ((flags&gl_map_flush_explicit) && !(flags&gl_map_write))){
                error(c,invalid_operation);return finish(0);
            }
            if(flags&gl_map_coherent){
                // 共享的宿主頁面同時是 Metal 緩衝與客體映射，客體不經 staging 即可更新 GPU 來源。
                const auto permissions=(flags&gl_map_write)?read_write:permission(Access::Read);
                const auto page_offset=static_cast<std::size_t>(offset)&~(GuestMemory::guest_page_size-1);
                const auto displacement=static_cast<std::size_t>(offset)-page_offset;
                const auto page_bytes=(displacement+static_cast<std::size_t>(length)+GuestMemory::guest_page_size-1)&~(GuestMemory::guest_page_size-1);
                auto pages=buffer->coherent_pages.subspan(page_offset,page_bytes);
                const auto base=map_host_memory(memory,buffer->coherent_owner,pages,permissions,false);
                if(!base){error(c,out_of_memory);return finish(0);}
                const auto pointer=base+displacement;
                mapping={pointer,static_cast<std::size_t>(offset),static_cast<std::size_t>(length),flags};
                buffer->access=0x88b7U+rw;
                return finish(pointer);
            }
            std::uint64_t pointer=0;
            try{
                pointer=allocate_heap(memory,static_cast<std::uint64_t>(length));
                if(!pointer){error(c,out_of_memory);return finish(0);}
                if(length && !(flags&invalidation)){
                    memory.write(GuestAddress{pointer},std::span(buffer->contents()).subspan(static_cast<std::size_t>(offset),static_cast<std::size_t>(length)));
                }
            }catch(const std::bad_alloc&){
                if(pointer)free_heap(memory,pointer,state);
                error(c,out_of_memory);return finish(0);
            }catch(...){
                if(pointer)free_heap(memory,pointer,state);
                throw;
            }
            mapping={pointer,static_cast<std::size_t>(offset),static_cast<std::size_t>(length),flags};
            buffer->access=0x88b7U+rw;
            return finish(pointer);
        }

        if(!mapping){error(c,invalid_operation);return finish(0);}
        const bool flush=operation==GlOperation::FlushMappedBufferRange;
        if(flush && !(mapping.flags&gl_map_flush_explicit)){error(c,invalid_operation);return finish(0);}
        const auto offset=flush?gl_size(1):0;
        const auto length=flush?gl_size(2):static_cast<std::int64_t>(mapping.length);
        const auto size=static_cast<std::int64_t>(mapping.length);
        if(offset<0 || length<0 || offset>size || length>size-offset){error(c,invalid_value);return finish(0);}

        bool committed=true;
        const bool write=(mapping.flags&gl_map_write) && !(mapping.flags&gl_map_coherent) &&
            (flush || !(mapping.flags&gl_map_flush_explicit));
        if(write && length){
            const auto start=mapping.address+static_cast<std::uint64_t>(offset);
            const std::array<std::uint64_t,6> args{reference,mapping.offset+static_cast<std::size_t>(offset),
                static_cast<std::uint64_t>(length),0,0,selector};
            try{
                auto source=memory.readable_prefix(GuestAddress{start},static_cast<std::size_t>(length));
                if(source.size()!=static_cast<std::size_t>(length)){
                    read_reusable(memory,start,static_cast<std::uint64_t>(length),c.input_scratch);
                    source=c.input_scratch;
                }
                committed=c.native->execute(GlOperation::WriteMappedBuffer,args,source)!=0;
            }catch(const std::bad_alloc&){error(c,out_of_memory);committed=false;}
            catch(const MemoryFault&){if(flush)error(c,invalid_operation);committed=false;}
        }
        if(flush)return finish(0);
        const auto retired=mapping;
        mapping={};
        release_buffer_mapping(retired);
        return finish(committed);
    }catch(const std::bad_alloc&){error(c,out_of_memory);return finish(0);}
}
