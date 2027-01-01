        // 命令保存完整繪製狀態及資料快照；錄製期間不提交 GPU，也不保留客體暫存指標。
        if(!graphics_handled && symbol=="CreateDeferredContext"){
            graphics_handled=true;auto device=typed(arg(0),Kind::Device);require(!u32(1) && !(device->creation_flags&1));
            if(arg(2)){
                output(2);write_pointer(arg(2),0);auto context=create(Kind::Context,device->root);context->context_type=1;(void)d3d11_deferred_contexts().add(context->root);
                // 次要命令環：worker 上不能改映射，留到協調者的下一個邊界（見 windows_d3d11.cpp 的 attach_record_stream）。
                if(graphics_local())bridge.record_pending.push_back(context->root);else attach_record_stream(context);
                write_pointer(arg(2),context->root);
            }
            else result=1;
        }else if(!graphics_handled && symbol=="FinishCommandList"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);
            require(context->context_type && std::none_of(context->context_fields->deferred_maps.begin(),context->context_fields->deferred_maps.end(),[](const auto& entry){return entry.second.pointer!=0;}));
            // 次要命令環：FinishCommandList 是同步方法，各路徑都先等環清空；側邊佇列裡剩下的命令依序併入。
            if(const auto* const record=context->context_fields->record_stream){
                if(record->head.load(std::memory_order_acquire)!=record->tail.load(std::memory_order_acquire))throw HostCallFault("延遲內容的命令環尚未清空就結束命令清單");
                for(auto& item:context->context_fields->side_commands)context->commands.push_back(std::move(item.second));
                context->context_fields->side_commands.clear();
            }
            if(arg(2)){output(2);write_pointer(arg(2),0);auto list=create(Kind::CommandList,context->device);list->commands=std::move(context->commands);write_pointer(arg(2),list->root);}
            context->commands.clear();context->context_fields->deferred_maps.clear();if(!u32(1))clear_bindings(context);
        }else if(!graphics_handled && symbol=="ExecuteCommandList"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context),list=typed(arg(1),Kind::CommandList);require(context->device==list->device);
            if(std::getenv("X64ARM_TRACE_GRAPHICS_COMMANDS"))std::fprintf(stderr,"[d3d11_commands] execute context=%llx type=%u list=%llx commands=%zu restore=%u\n",static_cast<unsigned long long>(context->root),context->context_type,static_cast<unsigned long long>(list->root),list->commands.size(),u32(2));
            ++bridge.command_list_epoch; // 清單可能改寫任何緩衝。
            for(const auto& command:list->commands)submit(context,command);
            if(!u32(2))clear_bindings(context);
        }else if(!graphics_handled && symbol=="CreateDeviceContextState"){
            // 整組管線狀態的容器，初值與新建立的裝置內容相同。引擎只有一種繪圖介面，EmulatedInterface 僅核對是否合法。
            graphics_handled=true;auto device=typed(arg(0),Kind::Device);if(arg(6))memory.check(GuestAddress{arg(6)},4,Access::Write);
            if(arg(7)){output(7);write_pointer(arg(7),0);}
            const auto guid=read_guid(memory,arg(5));const auto count=u32(3);
            const bool interface_valid=guid==IID_ID3D11Device || guid==IID_ID3D11Device1 || guid==d3d10_guid::IID_ID3D10Device || guid==d3d10_guid::IID_ID3D10Device1;
            std::uint32_t chosen=0;
            // 選清單中第一個引擎支援的等級（D3D11 最高 11_0），與裝置建立時的等級無關。
            if(arg(2) && count && count<=16)for(unsigned i=0;i<count && !chosen;++i){
                const auto level=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)+i*4},32));
                for(const auto known:{0x9100U,0x9200U,0x9300U,0xa000U,0xa100U,0xb000U,0xb100U})if(level==known && level<=0xb000U)chosen=level;
            }
            if(u32(1)>1 || (!(u32(1)&1) && (device->creation_flags&1)) || u32(4)!=7 || !interface_valid || !chosen){if(arg(6))memory.store(GuestAddress{arg(6)},32,0);result=invalid;}
            else{
                if(arg(6))memory.store(GuestAddress{arg(6)},32,chosen);
                if(!arg(7))result=1;
                else{auto value=create(Kind::ContextState,device->root);value->feature_level=chosen;write_pointer(arg(7),value->root);}
            }
        }else if(!graphics_handled && symbol=="SwapDeviceContextState"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);
            if(arg(2)){output(2);write_pointer(arg(2),0);}
            if(context->context_type)bridge.last_error="SwapDeviceContextState 不可用於延遲內容";
            else if(arg(1)){
                auto next=typed(arg(1),Kind::ContextState);require(next->device==context->device);
                if(!context->context_fields->active_state)context->context_fields->active_state=create(Kind::ContextState,context->device)->root;
                const auto previous=context->context_fields->active_state;
                if(previous!=next->root){
                    auto saved=typed(previous,Kind::ContextState);hold(next->root);
                    // 使用中的狀態就在內容本身：先移到原本的狀態物件，再取出新的。繫結持有的參照跟著移動，不必逐項增減。
                    const auto exchange=[&](Identity& target){
                        std::swap(context->bindings,target.bindings);std::swap(context->viewports,target.viewports);std::swap(context->scissors,target.scissors);
                        std::swap(context->blend_factor,target.blend_factor);std::swap(context->topology,target.topology);std::swap(context->index_format,target.index_format);
                        std::swap(context->index_offset,target.index_offset);std::swap(context->sample_mask,target.sample_mask);std::swap(context->stencil_reference,target.stencil_reference);
                        std::swap(context->predicate_value,target.predicate_value);auto& a=*context->pipeline;auto& b=*target.pipeline;
                        std::swap(a.strides,b.strides);std::swap(a.offsets,b.offsets);std::swap(a.stream_offsets,b.stream_offsets);std::swap(a.constant_first,b.constant_first);
                        std::swap(a.constant_count,b.constant_count);std::swap(a.linkage_constants,b.linkage_constants);std::swap(a.linkage_keys,b.linkage_keys);
                    };
                    exchange(*saved);exchange(*next);context->fixed_bindings.reset();context->context_fields->active_state=next->root;
                    // 內容原本持有的參照轉給呼叫端；不取回時釋放。
                    if(arg(2))write_pointer(arg(2),previous);else release(previous);
                }else if(arg(2)){hold(previous);write_pointer(arg(2),previous);}
            }
        }else if(!graphics_handled && (symbol=="GetContextType" || symbol=="GetContextFlags")){
            graphics_handled=true;const auto value=object(arg(0));require(value.kind==Kind::Context || (symbol=="GetContextFlags" && value.kind==Kind::CommandList));result=symbol=="GetContextType"?value.identity->context_type:0;
        }else if(!graphics_handled && (symbol=="Map" || symbol=="Unmap") && typed(arg(0),Kind::Context)->context_type){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context),resource=object(arg(1)).identity;require(resource->device==context->device && bool(resource->resource) && !resource->offered);
            const auto key=std::pair{resource->root,u32(2)};const auto view=subresource(resource,u32(2));const auto& d=resource->resource->desc;
            if(symbol=="Map"){
                const auto type=u32(3),usage=word(resource->desc,d.dimension==1?4:d.dimension==2?16:d.dimension==4?20:28),access=word(resource->desc,d.dimension==1?12:d.dimension==2?24:d.dimension==4?28:36);
                require(usage==2 && access==0x10000 && (type==4 || type==5) && !u32(4) && arg(5));
                memory.check(GuestAddress{arg(5)},pointer_size+8,Access::Write);
                auto found=context->context_fields->deferred_maps.find(key);require(found==context->context_fields->deferred_maps.end() || !found->second.pointer);
                if(type==5)require(d.dimension==1 && (d.bind&3) && found!=context->context_fields->deferred_maps.end());
                const auto pitch=d.dimension==1?std::array{d.width,1U}:graphics_format_pitch(d.format,std::max(1U,d.width>>view.level),std::max(1U,d.height>>view.level));
                const auto size=std::uint64_t{pitch[0]}*pitch[1]*std::max(1U,d.depth>>view.level);require(size && size<=512U*1024U*1024U);
                auto& map=context->context_fields->deferred_maps[key];map.view=view;map.row=pitch[0];map.image=pitch[0]*pitch[1];
                // 免複製更名（見 D3D11DiscardAliasPool）：WRITE_DISCARD 直接把配對交給應用程式（內容未定義，不清零）；NO_OVERWRITE 沿用同一配對。
                // 取不到配對時照原本的錄製路徑。
                if(type==4){
                    D3D11DiscardAliasPool::Pair pair;map.alias=nullptr;map.alias_recorded=false;
                    if(!u32(2) && d3d11_discard_alias_enabled() && d3d11_discard_alias_resource(*resource,false) && take_alias_pair(context->native,d.width,pair)){
                        map.alias=std::make_shared<D3D11DiscardAliasLease>(std::move(pair),bridge.discard_aliases);bridge.discard_aliases->renames.fetch_add(1,std::memory_order_relaxed);
                    }
                }
                if(map.alias){
                    map.bytes.clear();map.pointer=map.alias->pair.address;
                    write_pointer(arg(5),map.pointer);memory.store(GuestAddress{arg(5)+pointer_size},32,map.row);memory.store(GuestAddress{arg(5)+pointer_size+4},32,map.image);
                }else{
                if(type==4)map.bytes.assign(size,0);
                // 先取同大小的保留區塊（map_blocks，Unmap 時放回）：worker 只能從這裡取，d3d11_local_eligible 已核對區塊存在且不是寫入時複製頁。
                std::uint64_t pointer=0;
                if(const auto reuse=bridge.map_blocks.find(static_cast<std::size_t>(size));d3d11_map_block_reuse_enabled() && reuse!=bridge.map_blocks.end() && !reuse->second.empty()){
                    pointer=reuse->second.back();reuse->second.pop_back();bridge.map_block_bytes-=static_cast<std::size_t>(size);
                }else if(graphics_local())throw std::bad_alloc{};
                else pointer=allocate_heap(memory,size);
                if(!pointer)throw std::bad_alloc{};context->allocations.push_back(pointer);map.pointer=pointer;memory.write(GuestAddress{pointer},map.bytes);
                write_pointer(arg(5),pointer);memory.store(GuestAddress{arg(5)+pointer_size},32,map.row);memory.store(GuestAddress{arg(5)+pointer_size+4},32,map.image);
                }
            }else{
                const auto found=context->context_fields->deferred_maps.find(key);require(found!=context->context_fields->deferred_maps.end() && found->second.pointer);auto& map=found->second;
                // 重播時後端會換掉這個資源的內容：立即內容上的免複製更名就此停用（之後的 Map 退回複製路徑，NO_OVERWRITE 照常上傳）。
                resource->rename_blocked=true;resource->rename_adopted=false;
                if(map.alias && map.pointer==map.alias->pair.address){
                    // 免複製更名：內容已在配對的記憶體裡，命令只持有租約；重播時請後端換手（後端不接受時才以配對內容走捨棄寫入）。
                    if(!map.alias_recorded){
                        const auto row=map.row,image=map.image,width=d.width;
                        submit(context,{[view,lease=map.alias,row,image,width](auto& native){
                            if(!native.graphics_adopt_alias(view,lease->pair.alias,lease))native.graphics_write_discard(view,std::span<const std::uint8_t>(lease->pair.host,width),row,image);}});
                        map.alias_recorded=true;
                    }
                    map.pointer=0;
                }else{
                map.bytes=read_bytes(memory,map.pointer,map.bytes.size());const auto row=map.row,image=map.image;
                // 錄製的資料是整個子資源的完整內容（WRITE_DISCARD 從零開始、NO_OVERWRITE 接續同一份）：重播時以捨棄語義寫入，
                // 緩衝仍被排隊中的繪製使用時換一份新的儲存，不必以 blit 複製而中斷 render pass（Fire Strike 每幀約 130 次）。
                // X64ARM_D3D11_DEFERRED_MAP_DISCARD=0 恢復一般寫入。
                static const bool deferred_discard=[] {const auto* value=std::getenv("X64ARM_D3D11_DEFERRED_MAP_DISCARD");return !value || std::string_view(value)!="0";}();
                if(deferred_discard)submit(context,{[view,data=map.bytes,row,image](auto& native){native.graphics_write_discard(view,data,row,image);}});
                else submit(context,{[view,data=map.bytes,row,image](auto& native){native.graphics_write(view,data,row,image);}});
                // 區塊放回 map_blocks 給下一次同大小的 Map；放不下時照常釋放（worker 上由 d3d11_local_eligible 保證放得下）。
                if(!keep_block(map.pointer,map.bytes.size())){if(graphics_local())throw HostCallFault("worker 上的延遲 Unmap 無法保留區塊");require(free_heap(memory,map.pointer,state));}
                std::erase(context->allocations,map.pointer);map.pointer=0;
                }
            }
        }
