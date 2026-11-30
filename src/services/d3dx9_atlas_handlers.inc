        const bool partition_only=symbol=="D3DXUVAtlasPartition";
        const bool pack_only=symbol=="D3DXUVAtlasPack";
        const bool new_atlas_mesh=symbol=="D3DXUVAtlasCreate" || partition_only;
        const bool procedural_signal=symbol=="D3DXComputeIMTFromSignal";
        const bool atlas_handled=procedural_signal || new_atlas_mesh || pack_only || symbol=="D3DXComputeIMTFromPerVertexSignal" || symbol=="D3DXComputeIMTFromPerTexelSignal" || symbol=="D3DXComputeIMTFromTexture";
        if(atlas_handled){
            mesh_handled=true;
            using AtlasMode=d3dx_atlas::Mode;
            const unsigned mesh_out=partition_only?11U:14U;
            const unsigned stretch_out=partition_only?15U:17U;
            D3DXAtlasOperation* operation=nullptr;
            for(auto& [key,item]:bridge.atlas_operations){(void)key;if(item.thread==threads_.current && item.stack==state.reg(Gpr::Rsp) && item.service.symbol==service.symbol){operation=&item;break;}}
            if(!operation){
                auto mesh=get(arg(0),Kind::Mesh);d3dx_atlas::Request request;request.indices=mesh_indices(*mesh);
                for(const auto& position:positions(*mesh))request.positions.push_back({position[0],position[1],position[2]});
                D3DXAtlasOperation next;next.id=++bridge.next_atlas_operation;next.thread=threads_.current;next.stack=state.reg(Gpr::Rsp);next.service=service;next.mesh=mesh;
                next.stride=mesh->stream_stride;next.flags=mesh->flags;next.declaration=mesh->presentation;
                if(new_atlas_mesh){next.attributes=mesh->pixels;next.vertices=get(mesh->vertex_buffer,Kind::VertexBuffer)->pixels;}
                const auto floats=[&](std::uint64_t pointer,std::uint64_t count){require(pointer && count<=128U*1024U*1024U);auto bytes=read(pointer,count*4);std::vector<float> values(count);std::memcpy(values.data(),bytes.data(),bytes.size());for(auto v:values)require(std::isfinite(v));return values;};
                const auto integers=[&](std::uint64_t pointer,std::size_t count,bool adjacency_values=true){require(pointer);auto bytes=read(pointer,count*4);std::vector<unsigned> values(count);std::memcpy(values.data(),bytes.data(),bytes.size());if(adjacency_values)for(auto v:values)require(v==UINT32_MAX || v<mesh->height);return values;};
                if(new_atlas_mesh || pack_only){
                    if(!partition_only){
                        const unsigned size_arg=pack_only?1U:3U;
                        request.width=u(size_arg);request.height=u(size_arg+1);request.gutter=scalar_arg(size_arg+2);
                        require(request.width && request.height && request.width<=16384 && request.height<=16384 &&
                                std::isfinite(request.gutter) && request.gutter>=0);
                    }
                    const unsigned texture_arg=pack_only?4U:(partition_only?3U:6U);
                    next.texture_index=u(texture_arg);
                    const auto element=offset_of(*mesh,5,next.texture_index);
                    require(element!=UINT32_MAX && mesh->presentation[element+4]>=1 && mesh->presentation[element+4]<=3);
                    request.adjacency=integers(arg(texture_arg+1),request.indices.size());
                    const unsigned callback_arg=pack_only?6U:(texture_arg+4);
                    next.callback=arg(callback_arg);request.frequency=scalar_arg(callback_arg+1);
                    next.context=arg(callback_arg+2);request.options=u(callback_arg+3);
                    require(std::isfinite(request.frequency) && request.frequency>=0);
                    if(pack_only){
                        request.mode=AtlasMode::Pack;
                        require(!request.options);
                        for(const auto& uv:positions(*mesh,5,next.texture_index,2))
                            request.texcoords.push_back({uv[0],uv[1]});
                        if(arg(10)){
                            auto labels=get(arg(10),Kind::Blob);
                            require(labels->pixels.size()>=mesh->height*sizeof(unsigned));
                            const auto bytes=labels->mapped?read(labels->mapped,mesh->height*sizeof(unsigned)):labels->pixels;
                            for(std::size_t i=0;i<request.adjacency.size();++i){
                                const auto neighbor=request.adjacency[i];
                                if(neighbor!=UINT32_MAX)require(word(bytes,(i/3)*4)==word(bytes,std::size_t(neighbor)*4));
                            }
                        }
                    }else{
                        request.mode=partition_only?AtlasMode::Partition:AtlasMode::Create;
                        output(mesh_out);
                        if(arg(mesh_out+1))output(mesh_out+1);
                        if(arg(mesh_out+2))output(mesh_out+2);
                        if(partition_only)output(14);
                        request.charts=u(1);request.stretch=scalar_arg(2);
                        require(std::isfinite(request.stretch) && request.stretch>=0 && request.stretch<=1 &&
                                !(request.options&~3U) && request.options!=3);
                        if(arg(texture_arg+2))request.false_edges=integers(arg(texture_arg+2),request.indices.size(),false);
                        if(arg(texture_arg+3))request.imt=floats(arg(texture_arg+3),mesh->height*3ULL);
                    }
                }else if(procedural_signal){
                    output(9);request.mode=AtlasMode::ProceduralSignal;next.texture_index=u(1);
                    request.dimension=u(2);request.max_uv_distance=scalar_arg(3);request.options=u(4);
                    require(request.dimension && request.dimension<=4096 && std::isfinite(request.max_uv_distance) &&
                            request.max_uv_distance>0 && !(request.options&~3U) && arg(5));
                    for(const auto& uv:positions(*mesh,5,next.texture_index,2)){
                        require(std::isfinite(uv[0]) && std::isfinite(uv[1]));
                        request.texcoords.push_back({uv[0],uv[1]});
                    }
                    next.signal_callback=arg(5);next.signal_context=arg(6);next.callback=arg(7);next.context=arg(8);
                    next.sample=std::make_shared<d3dx_atlas::SignalSample>();
                }else if(symbol=="D3DXComputeIMTFromPerVertexSignal"){
                    output(7);request.mode=AtlasMode::VertexSignal;request.dimension=u(2);request.stride=u(3);require(!u(4) && request.dimension && request.dimension<=4096 && request.stride>=request.dimension*4 && request.stride%4==0);
                    request.signal=floats(arg(1),std::uint64_t{request.stride/4}*(mesh->width-1)+request.dimension);next.callback=arg(5);next.context=arg(6);
                }else{
                    const bool texture=symbol=="D3DXComputeIMTFromTexture";request.mode=texture?AtlasMode::Texture:AtlasMode::TexelSignal;next.texture_index=u(texture?2:1);
                    for(const auto& uv:positions(*mesh,5,next.texture_index,2))request.texcoords.push_back({uv[0],uv[1]});
                    if(texture){
                        output(6);auto texture_object=get(arg(1),Kind::Texture);auto surface=get(texture_object->subresources.at(0),Kind::Surface);require(!surface->mapped);read_surface(*surface);
                        request.width=surface->width;request.height=surface->height;request.options=u(3);request.components=request.dimension=4;next.callback=arg(4);next.context=arg(5);
                        auto rgba=texture_image::transform(surface->pixels,native_format(surface->format),{surface->width,surface->height,1},{0,0,0,surface->width,surface->height,1},2,{surface->width,surface->height,1},1);
                        request.signal.resize(rgba.size()/4);std::memcpy(request.signal.data(),rgba.data(),rgba.size());
                    }else{
                        output(10);request.width=u(3);request.height=u(4);request.dimension=u(5);request.components=u(6);request.options=u(7);next.callback=arg(8);next.context=arg(9);
                        require(request.width && request.height && request.width<=16384 && request.height<=16384 && request.dimension && request.dimension<=request.components && request.components<=4096);
                        request.signal=floats(arg(2),std::uint64_t{request.width}*request.height*request.components);
                    }require(!(request.options&~3U));
                }
                next.output=std::make_shared<d3dx_atlas::Result>();auto result_data=next.output;
                const bool report=next.callback!=0;
                next.worker=std::make_unique<NativeProgressJob>(report || procedural_signal,
                    [request=std::move(request),result_data,sample=next.sample,report](const NativeProgressJob::Progress& notify){
                        if(!sample)return d3dx_atlas::run(request,notify,*result_data);
                        // 取樣與進度使用同一個同步交接；等待客體回覆期間，演算法保有輸出陣列。
                        const auto evaluate=[&](d3dx_atlas::SignalSample point){
                            *sample=point;
                            const auto hr=notify(0);
                            *sample={};
                            return hr;
                        };
                        const auto status=[&](float progress){return report?notify(progress):0U;};
                        return d3dx_atlas::run(request,status,*result_data,evaluate);
                    });
                operation=&bridge.atlas_operations.emplace(next.id,std::move(next)).first->second;
            }
            if(operation->callback_result){
                const auto hr=*operation->callback_result;
                if(!(hr&0x80000000U) && operation->sample && !operation->sample->values.empty()){
                    auto values=operation->sample->values;
                    memory.read(GuestAddress{operation->sample_buffer},
                                std::span(reinterpret_cast<std::uint8_t*>(values.data()),values.size_bytes()));
                }
                operation->callback_result.reset();
                operation->worker->reply(hr);
            }
            float progress=0;
            if(operation->worker->wait(progress)){
                GuestCallback callback{};
                if(operation->sample && !operation->sample->values.empty()){
                    const auto& sample=*operation->sample;
                    if(!operation->sample_buffer)operation->sample_buffer=allocate_heap(memory,sample.values.size_bytes());
                    require(operation->sample_buffer,out_of_memory);
                    callback.target=operation->signal_callback;
                    callback.arguments={0,sample.face,sample.values.size(),operation->signal_context,operation->sample_buffer};
                    callback.argument_bytes.resize(sizeof(sample.uv));
                    std::memcpy(callback.argument_bytes.data(),sample.uv.data(),sizeof(sample.uv));
                    callback.argument_bytes_index=0;
                }else{
                    require(std::isfinite(progress));
                    callback.target=operation->callback;callback.arguments={bits(progress),operation->context};
                    callback.floating_arguments=1;
                }
                start_callbacks(state,memory,{std::move(callback)},Continuation::D3DXProgressOperation,operation->id);return std::nullopt;
            }
            result=operation->worker->result;const auto& produced=*operation->output;
            if(new_atlas_mesh){
                if(arg(stretch_out))memory.store(GuestAddress{arg(stretch_out)},32,bits(produced.stretch));
                if(arg(stretch_out+1))memory.store(GuestAddress{arg(stretch_out+1)},32,produced.charts);
            }
            if(result&0x80000000U){if(std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS"))std::fprintf(stderr,"[d3dx9 atlas] %s HRESULT=%08x %s\n",std::string(symbol).c_str(),static_cast<unsigned>(result),operation->worker->error.c_str());}
            else if(pack_only){
                auto mesh=get(arg(0),Kind::Mesh);
                auto vb=get(mesh->vertex_buffer,Kind::VertexBuffer);
                require(!vb->mapped && produced.uv.size()==mesh->width && mesh->presentation==operation->declaration);
                const auto e=offset_of(*mesh,5,operation->texture_index);
                const unsigned offset=unsigned(mesh->presentation[e+2])|(unsigned(mesh->presentation[e+3])<<8);
                auto pixels=vb->pixels;
                for(std::size_t i=0;i<produced.uv.size();++i){
                    const auto at=i*mesh->stream_stride+offset;
                    put(pixels,at,bits(produced.uv[i][0]));put(pixels,at+4,bits(produced.uv[i][1]));
                }
                // 就地更新 UV。既有 Lock 的常駐副本與下次 Metal 上傳須看到相同內容。
                if(vb->lock_shadow)memory.write(GuestAddress{vb->lock_shadow},pixels);
                vb->pixels.swap(pixels);
                ++vb->content_generation;vb->upload_rename=true;
            }else if(new_atlas_mesh){
                require(produced.uv.size()==produced.remap.size() && produced.indices.size()==operation->mesh->height*3ULL && produced.partitions.size()==operation->mesh->height);
                auto mesh=make_mesh(operation->mesh->height,static_cast<unsigned>(produced.uv.size()),operation->flags|(produced.uv.size()>65536?1U:0U),operation->declaration,operation->mesh->parent);
                std::shared_ptr<Object> partition,remap,seams;
                try{
                    auto vb=get(mesh->vertex_buffer,Kind::VertexBuffer),ib=get(mesh->index_buffer,Kind::IndexBuffer);const auto element=offset_of(*mesh,5,operation->texture_index);const unsigned offset=unsigned(mesh->presentation[element+2])|unsigned(mesh->presentation[element+3])<<8;
                    for(unsigned i=0;i<mesh->width;++i){require(produced.remap[i]<operation->vertices.size()/operation->stride);std::copy_n(operation->vertices.begin()+produced.remap[i]*operation->stride,operation->stride,vb->pixels.begin()+i*operation->stride);put(vb->pixels,i*operation->stride+offset,bits(produced.uv[i][0]));put(vb->pixels,i*operation->stride+offset+4,bits(produced.uv[i][1]));}
                    for(unsigned i=0;i<produced.indices.size();++i){require(produced.indices[i]<mesh->width);if(mesh->flags&1)put(ib->pixels,i*4,produced.indices[i]);else {ib->pixels[i*2]=static_cast<std::uint8_t>(produced.indices[i]);ib->pixels[i*2+1]=static_cast<std::uint8_t>(produced.indices[i]>>8);}}
                    mesh->pixels=operation->attributes;
                    if(arg(mesh_out+1))partition=blob(std::span(reinterpret_cast<const std::uint8_t*>(produced.partitions.data()),produced.partitions.size()*4));
                    if(arg(mesh_out+2))remap=blob(std::span(reinterpret_cast<const std::uint8_t*>(produced.remap.data()),produced.remap.size()*4));
                    if(partition_only){
                        require(produced.adjacency.size()==produced.indices.size());
                        seams=blob(std::span(reinterpret_cast<const std::uint8_t*>(produced.adjacency.data()),produced.adjacency.size()*4));
                    }
                    if(partition)store_pointer(arg(mesh_out+1),partition->root);
                    if(remap)store_pointer(arg(mesh_out+2),remap->root);
                    if(seams)store_pointer(arg(14),seams->root);
                    store_pointer(arg(mesh_out),mesh->root);
                }catch(...){if(seams)release(seams->root);if(partition)release(partition->root);if(remap)release(remap->root);release(mesh->root);throw;}
            }else{
                const unsigned destination=procedural_signal?9:symbol=="D3DXComputeIMTFromPerVertexSignal"?7:symbol=="D3DXComputeIMTFromTexture"?6:10;
                store_pointer(arg(destination),blob(std::span(reinterpret_cast<const std::uint8_t*>(produced.imt.data()),produced.imt.size()*4))->root);
            }
        }
