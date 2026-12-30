        if(symbol=="OfferResources" || symbol=="ReclaimResources" || symbol=="OfferResources1" || symbol=="ReclaimResources1"){
            graphics_handled=true;auto device=typed(arg(0),Kind::DxgiDevice);
            const bool offer=symbol=="OfferResources" || symbol=="OfferResources1";require(u32(1)>0 && u32(1)<=2048 && arg(2));
            if(offer)require(u32(3)>=1 && u32(3)<=3 && (symbol!="OfferResources1" || !(u32(4)&~1U))); // DXGI_OFFER_RESOURCE_FLAG_ALLOW_DECOMMIT
            else if(arg(3))memory.check(GuestAddress{arg(3)},std::size_t{u32(1)}*4,Access::Write);
            std::vector<std::shared_ptr<Identity>> resources;resources.reserve(u32(1));
            for(unsigned i=0;i<u32(1);++i){
                const auto ptr=memory.load(GuestAddress{arg(2)+i*pointer_size},pointer_bits);
                auto id=typed(ptr,Kind::DxgiResource);require(id->device==device->root && id->resource && id->subresource_maps.empty());
                const auto dimension=id->resource->desc.dimension;
                const auto usage=word(id->desc,dimension==1?4:dimension==2?16:dimension==4?20:28);
                require(usage!=1 && !(id->resource->desc.misc&(2U|0x100U|0x800U)) && (offer || id->offered));
                resources.push_back(std::move(id));
            }
            if(offer){
                // Metal 資源仍實際駐留，不任意丟棄內容；先完成使用中命令，並解除所有 context 綁定。
                device->native->graphics_flush(true);
                struct Binding {std::uint64_t* slot;std::uint64_t address;bool retained,internal;};
                std::vector<Binding> detached;
                for(auto& [pointer,item]:bridge.objects){
                    (void)pointer;if((item.kind!=Kind::Context && item.kind!=Kind::ContextState) || item.identity->device!=device->root)continue;
                    for(auto& [name,values]:item.identity->bindings){for(auto& value:values)if(value){
                        auto bound=object(value).identity;if(bound->texture)bound=object(bound->texture).identity;
                        if(std::find(resources.begin(),resources.end(),bound)!=resources.end()){
                            detached.push_back({&value,value,!item.identity->weak_bindings,internal_binding(*item.identity,name)});
                        }
                    }}
                }
                for(const auto& item:detached)*item.slot=0;
                // 管線保有的資源綁定依原本持有方式釋放，保留客體的 COM 引用。
                for(const auto& item:detached)if(item.retained)release_object(release_object,item.address,item.internal);
            }
            for(unsigned i=0;i<resources.size();++i){resources[i]->offered=offer;// 內容一律保留：Discarded=FALSE 與 DXGI_RECLAIM_RESOURCE_RESULT_OK 都是 0。
                if(!offer && arg(3))memory.store(GuestAddress{arg(3)+4*i},32,0);}
        }else if(symbol=="DxgiTrim"){
            // 送出並完成進行中的命令，讓後端回收這些命令占用的暫存；資源內容與繫結不變。
            graphics_handled=true;typed(arg(0),Kind::DxgiDevice)->native->graphics_flush(true);
        }else if(symbol=="EnqueueSetEvent"){
            graphics_handled=true;auto device=typed(arg(0),Kind::DxgiDevice);const auto event=runtime_.wait_objects.find(arg(1));
            require(event!=runtime_.wait_objects.end() && event->second.kind==WaitObject::Kind::Event && (event->second.access&2));
            device->native->graphics_flush(true);event->second.set_signal(true);
        }else if(symbol=="QueryResourceResidency"){
            graphics_handled=true;auto device=typed(arg(0),Kind::DxgiDevice);require(u32(3)<=2048);
            memory.check(GuestAddress{arg(2)},std::size_t{u32(3)}*4,Access::Write);
            for(unsigned i=0;i<u32(3);++i){const auto id=object(memory.load(GuestAddress{arg(1)+i*pointer_size},pointer_bits)).identity;require(resource_kind(id->kind) && id->device==device->root && id->resource);}
            for(unsigned i=0;i<u32(3);++i)memory.store(GuestAddress{arg(2)+4*i},32,1); // 實際由 Metal 持有的 UMA 資源。
        }else if(symbol=="CreateSurface"){
            // 單層、單一 mip 的 2D 貼圖，以 IDXGISurface 交回；同一物件可再查詢 ID3D11Texture2D。
            graphics_handled=true;auto device=typed(arg(0),Kind::DxgiDevice);const auto count=u32(2),usage=u32(3);
            require(arg(1) && arg(5) && count && count<=2048);
            memory.check(GuestAddress{arg(5)},std::size_t{count}*pointer_size,Access::Write);
            for(unsigned i=0;i<count;++i)write_pointer(arg(5)+std::uint64_t{i}*pointer_size,0);
            const auto source=read_bytes(memory,arg(1),20);
            GraphicsResourceDesc d;d.dimension=3;d.width=word(source,0);d.height=word(source,4);d.levels=1;d.layers=1;
            d.format=word(source,8);d.samples=word(source,12);d.sample_quality=word(source,16);
            // DXGI_USAGE：著色器輸入、繪圖目標、無序存取對應綁定旗標；SHARED 對應共用資源。低四位元是 CPU 存取方式。
            const auto access=usage&15U;require(!(usage&~0x7ffU) && access<=3);
            d.bind=(usage&0x10U?8U:0U)|(usage&0x20U?0x20U:0U)|(usage&0x400U?0x80U:0U);d.misc=usage&0x80U?2U:0U;
            require(d.width && d.width<=16384 && d.height && d.height<=16384 && d.format && (d.samples==1 || d.samples==2 || d.samples==4 || d.samples==8));
            require(!d.sample_quality || d.sample_quality==UINT32_MAX || d.sample_quality==UINT32_MAX-1U);
            require(device->native->graphics_samples_supported(d.format,d.samples));
            require(d.samples==1 || (!access && !(d.bind&0x80U)));
            require(access!=1 || (d.bind && !(d.bind&0xa0U)));require(access<2 || !d.bind);require(!d.misc || (!access && d.samples==1));
            if(graphics_format_bc_family(d.format))require(!(d.width%4) && !(d.height%4) && !(d.bind&~8U) && d.samples==1);
            const std::array<std::uint32_t,11> words{d.width,d.height,1,1,d.format,d.samples,d.sample_quality,
                access==1?2U:access?3U:0U,d.bind,access==1?0x10000U:access?0x30000U:0U,d.misc};
            std::shared_ptr<GraphicsResource> opened;
            if(arg(4))if(const auto handle=memory.load(GuestAddress{arg(4)},pointer_bits)){
                require(count==1);const auto found=bridge.shared_resource(handle);opened=found?found->resource.lock():std::shared_ptr<GraphicsResource>{};
                require(opened && opened->desc.dimension==3 && opened->desc.width==d.width && opened->desc.height==d.height && opened->desc.format==d.format);
                if(auto producer=found->producer.lock())producer->graphics_flush(true);
            }
            std::vector<std::shared_ptr<Identity>> surfaces;surfaces.reserve(count);
            try{
                for(unsigned i=0;i<count;++i){
                    auto native=opened?opened:device->native->graphics_resource(d);
                    auto id=create(Kind::Texture,device->root);surfaces.push_back(id);id->resource=std::move(native);
                    id->desc.resize(sizeof(words));std::memcpy(id->desc.data(),words.data(),sizeof(words));
                    std::ranges::copy(words,id->texture_desc.begin());
                    (void)interface(id,Kind::DxgiSurface);
                }
            }catch(...){for(const auto& id:surfaces)release(id->root);throw;}
            // 介面共用同一個引用計數，建立時的那一份直接交給呼叫端。
            for(unsigned i=0;i<count;++i)write_pointer(arg(5)+std::uint64_t{i}*pointer_size,surfaces[i]->interfaces.at(Kind::DxgiSurface));
        }else if(symbol=="DxgiSurfaceGetDesc"){
            graphics_handled=true;const auto surface=typed(arg(0),Kind::DxgiSurface);
            require(arg(1)!=0);const auto& desc=surface->resource->desc;
            const std::array<std::uint32_t,5> words{desc.width,desc.height,desc.format,desc.samples,word(surface->desc,24)};
            memory.write(GuestAddress{arg(1)},{reinterpret_cast<const std::uint8_t*>(words.data()),sizeof(words)});
        }else if(symbol=="DxgiResourceUsage" || symbol=="DxgiSetEvictionPriority" || symbol=="DxgiGetEvictionPriority" || symbol=="DxgiSharedHandle"){
            graphics_handled=true;auto id=typed(arg(0),Kind::DxgiResource);
            if(symbol=="DxgiSetEvictionPriority")id->priority=u32(1);
            else if(symbol=="DxgiGetEvictionPriority")memory.store(GuestAddress{arg(1)},32,id->priority);
            else if(symbol=="DxgiSharedHandle"){
                write_pointer(arg(1),0);if(!id->resource || !(id->resource->desc.misc&2))result=0x887a0001U;
                else write_pointer(arg(1),bridge.share(id->resource,id->native,id->desc));
            }
            else {require(bool(id->resource));const auto bind_flags=id->resource->desc.bind;std::uint32_t usage=0;
                if(bind_flags&8)usage|=0x10;if(bind_flags&0x20)usage|=0x20;if(bind_flags&0x80)usage|=0x400;
                memory.store(GuestAddress{arg(1)},32,usage);}
        }
