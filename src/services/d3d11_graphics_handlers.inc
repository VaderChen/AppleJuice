        static const bool discard_enabled=[] {const auto* value=std::getenv("X64ARM_GRAPHICS_DISCARD_RENAME");return !value || std::string_view(value)!="0";}();
        // 持久映射：D3D11 的 DYNAMIC 資源只有 CPU 能經 Map 寫入，GPU 唯讀，所以 CPU 端資料就是權威內容。
        // 子資源第一次映射後保留客體 heap 區塊，之後 WRITE_DISCARD／WRITE_NO_OVERWRITE 直接回傳同一區塊（內容是上次寫入的資料），
        // 不等 GPU、不讀回、不重新配置；Unmap 仍照常上傳。其他寫入路徑（UpdateSubresource、Copy*）使區塊失效。
        // Steam GPU 程序實測 Map 平均 0.35 ms，主要在 graphics_read 的 wait_resource。X64ARM_D3D11_PERSISTENT_MAP=0 關閉。
        static const bool persistent_maps_enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_PERSISTENT_MAP");return !value || std::string_view(value)!="0";}();
        // 從未寫入的 STAGING 資源 Map 回零填區塊、不讀回 GPU（見 Identity::pristine）。X64ARM_D3D11_PRISTINE_STAGING=0 關閉。
        static const bool pristine_staging_enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_PRISTINE_STAGING");return !value || std::string_view(value)!="0";}();
        const auto drop_persistent=[&](auto& target){
            for(auto it=target->persistent_maps.begin();it!=target->persistent_maps.end();){
                if(target->subresource_maps.contains(it->first)){++it;continue;}
                // 免複製更名的配對不是 heap 區塊：放掉租約即可（後端仍以別名緩衝持有目前內容）。
                if(target->rename_current && !it->first && it->second.pointer==target->rename_current->pair.address){target->rename_current=nullptr;target->rename_adopted=false;it=target->persistent_maps.erase(it);continue;}
                if(!keep_block(it->second.pointer,it->second.size) && !free_heap(memory,it->second.pointer,state))throw HostCallFault("D3D11 持久映射記憶體已被客體破壞");
                std::erase(target->allocations,it->second.pointer);it=target->persistent_maps.erase(it);
                if(d3d11_stream_){const std::lock_guard lock(d3d11_stream_->front_dropped_mutex);d3d11_stream_->front_dropped.push_back(target->root);d3d11_stream_->front_epoch.fetch_add(1,std::memory_order_release);}
            }
        };
        // 共用物件操作，集中管理 COM 綁定的強參照與 guest pointer 寬度。
        const auto depth_family=[](std::uint32_t format)->std::array<std::uint32_t,4>{
            if(format>=19 && format<=22)return {19,20,21,22};
            if(format>=39 && format<=43)return {39,40,41,0};
            if(format>=44 && format<=47)return {44,45,46,47};
            if(format>=53 && format<=59)return {53,55,56,0};
            return {};
        };
        const auto copy_format_family=[](std::uint32_t format){
            // DXGI typeless 家族允許逐位元複製；不依通道值做轉換。
            constexpr std::array<std::array<unsigned,2>,20> groups{{{1,4},{5,8},{9,14},{15,18},{19,22},{23,25},{27,32},{33,38},{39,43},{44,47},{48,52},{53,59},{60,64},{70,72},{73,75},{76,78},{79,81},{82,84},{94,96},{97,99}}};
            for(const auto& group:groups)if(format>=group[0] && format<=group[1])return group[0];
            if(format==87 || format==90 || format==91)return 90U;
            if(format==88 || format==92 || format==93)return 92U;
            return format;
        };
        // 另允許位元大小相同的 BC 與未壓縮格式互拷（D3D10.1 起；未壓縮一個 texel 對應一個 4×4 區塊）：
        // 64 位元區塊（BC1、BC4）↔ R16G16B16A16／R32G32，128 位元區塊（BC2／3／5／6H／7）↔ R32G32B32A32。
        const auto copy_compatible=[&](std::uint32_t a,std::uint32_t b){
            const auto family=[&](std::uint32_t format)->unsigned{const auto f=copy_format_family(format);
                if(f==70 || f==79)return 1;if(f==73 || f==76 || f==82 || f==94 || f==97)return 2;if(f==9 || f==15)return 3;if(f==1)return 4;return 0;};
            if(copy_format_family(a)==copy_format_family(b))return true;
            const auto x=family(a),y=family(b);return (x==1 && y==3) || (x==3 && y==1) || (x==2 && y==4) || (x==4 && y==2);
        };
        const auto require=[&](bool value){if(!value)throw D3D11CallRejected("D3D11 參數或狀態不合法："+std::string(symbol));};
        const auto write_pointer=[&](std::uint64_t at,std::uint64_t value){memory.store(GuestAddress{at},pointer_bits,value);};
        const auto bytes32=[&](std::uint64_t at,std::uint32_t count){std::vector<std::uint32_t> values(count);for(unsigned i=0;i<count;++i)values[i]=static_cast<std::uint32_t>(memory.load(GuestAddress{at+4*i},32));return values;};
        // 綁定資格與提交順序和前置快路徑共用（d3d11_setter_front_path.inc）；這裡的持有／釋放含最後一次釋放的銷毀與延後銷毀。
        const auto texture_of=[&](std::uint64_t pointer)->const Identity& {return *object(pointer).identity;};
        const auto bind=[&](const std::shared_ptr<Identity>& context,const std::string& name,std::uint32_t start,std::span<const std::uint64_t> values,std::size_t limit){
            require(start<=limit && values.size()<=limit-start);for(auto value:values)if(value){auto id=object(value).identity;require(d3d11_bindable(*context,*id,texture_of));}
            d3d11_commit_bindings(context->bindings[name],start,values,limit,context->weak_bindings,
                [&](std::uint64_t value){hold_binding(*context,name,value);},[&](std::uint64_t old){release_binding(*context,name,old);});
        };
        const auto bind_one=[&](const std::shared_ptr<Identity>& context,const std::string& name,std::uint64_t value){const std::array values{value};bind(context,name,0,values,1);};
        const auto binding=[&](const std::shared_ptr<Identity>& context,const std::string& name,std::size_t index=0)->std::uint64_t{const auto found=context->bindings.find(name);return found!=context->bindings.end() && index<found->second.size()?found->second[index]:0;};
        // 跨裝置共用、分塊及 D3D11On12 的別名無法單憑目前內容的資源綁定判定相依性。
        const auto clear_tracking=[&](const auto& context,const GraphicsView& view)->std::uint32_t{
            constexpr auto shared_or_tiled=0x2U|0x100U|0x800U|0x40000U;
            if(!view.resource || view.resource->desc.dimension==1 || (view.resource->desc.misc&shared_or_tiled) ||
               !object(context->device).identity->swap_fields->on12_refs.empty())return 0;
            return graphics_clear_implicit;
        };
        const auto view_of=[&](std::uint64_t pointer){if(!pointer)return GraphicsView{};auto id=object(pointer).identity;require(bool(id->resource) || bool(id->graphics_view.resource));return id->graphics_view.resource?id->graphics_view:GraphicsView{id->resource,id->resource->desc.format,0,id->resource->desc.levels,0,id->resource->desc.layers};};
        const auto subresource=[&](const std::shared_ptr<Identity>& resource,std::uint32_t index){require(bool(resource->resource));const auto& d=resource->resource->desc;require(index<d.levels*d.layers);return GraphicsView{resource->resource,d.format,index%d.levels,1,index/d.levels,1};};
        const auto clear_bindings=[&](const std::shared_ptr<Identity>& context){auto previous=std::move(context->bindings);context->bindings.clear();context->fixed_bindings.reset();if(!context->weak_bindings)for(const auto& [name,values]:previous){for(auto pointer:values)if(pointer)release_binding(*context,name,pointer);}context->viewports.clear();context->scissors.clear();context->pipeline->strides={};context->pipeline->offsets={};context->pipeline->stream_offsets={};context->topology=0;context->index_format=42;context->index_offset=0;context->blend_factor={1,1,1,1};context->sample_mask=UINT32_MAX;context->stencil_reference=0;context->predicate_value=false;context->pipeline->constant_first={};context->pipeline->constant_count={};};
        const auto submit=[&](const std::shared_ptr<Identity>& context,RecordedGraphicsCommand command,bool predicable=true){
            if(predicable)if(const auto pointer=binding(context,"Predicate")){
                const auto query=object(pointer).identity;const auto expected=context->predicate_value;
                auto execute=std::move(command.execute);command.execute=[query,expected,execute=std::move(execute)](auto& native){
                    if(!query->query_fields->query_ready)throw std::invalid_argument("predicate 尚無已完成的查詢結果");
                    const bool value=word(query->query_fields->query_data,0)!=0;
                    if(std::getenv("X64ARM_TRACE_PREDICATION"))std::fprintf(stderr,"[predication] value=%u expected=%u execute=%u\n",static_cast<unsigned>(value),static_cast<unsigned>(expected),static_cast<unsigned>(value!=expected));
                    if(value!=expected)execute(native);
                };
            }
            if(context->context_type)d3d11_record_command(*context,std::move(command));
            else {command.execute(*context->native);context->draws+=command.draws;context->dispatches+=command.dispatches;bridge.graphics_draws+=command.draws;bridge.graphics_dispatches+=command.dispatches;}
        };
        // staging 資源的 GPU 存取排入後記下完成旗標（解構時取得，依序排在本次命令之後）：Map 帶 DO_NOT_WAIT 時據此回覆，
        // 已完成的緩衝讀回不必等命令執行緒排空。延遲內容的命令在 ExecuteCommandList 才執行，旗標也錄成命令，重播到該處時才取得。
        struct StagingFence {
            std::shared_ptr<Identity> context,target,source;
            void arm(const std::shared_ptr<Identity>& owner,const std::shared_ptr<Identity>& destination,const std::shared_ptr<Identity>& origin){
                const auto staging=[](const std::shared_ptr<Identity>& id){
                    if(!id || !id->resource || id->desc.empty())return false;const auto& d=id->resource->desc;
                    return word(id->desc,d.dimension==1?4:d.dimension==2?16:d.dimension==4?20:28)==3;
                };
                if(staging(destination))target=destination;
                if(staging(origin))source=origin;
                if(target || source)context=owner;
                if(target && owner->context_type)target->deferred_staging_write=true;
            }
            static void note(NativeOpenGlContext& native,const std::shared_ptr<Identity>& target,const std::shared_ptr<Identity>& source){
                const auto fence=native.graphics_fence_pending();if(target)target->gpu_fence=fence;if(source)source->gpu_fence=fence;
            }
            ~StagingFence(){
                if(!context)return;
                try{
                    if(context->context_type)d3d11_record_command(*context,{[target=target,source=source](auto& native){note(native,target,source);}});
                    else note(*context->native,target,source);
                }catch(...){}
            }
        };
        // 與 submit 的立即路徑相同的條件與計數；X64ARM_D3D11_DIRECT_DRAW=0 回到一律經 submit（同引擎對照）。
        const auto direct_submit=[&](const std::shared_ptr<Identity>& context){return d3d11_direct_draw_enabled() && !context->context_type && !binding(context,"Predicate");};
        // 明確的 Flush／Flush1。OpenSharedResource 文件規定共用貼圖更新後要對該裝置呼叫 Flush；引擎沒有 keyed mutex，開啟時的同步只有一次，之後只靠這裡。
        // 有存活的共用貼圖時，等用到它的 GPU 工作完成才返回：兩個裝置各有 Metal 佇列，只提交不保證消費端之後的命令看得到新內容。
        // 不使用它的工作不必等；全部釋放後恢復排入就返回（只在播放影片時共用過一次的程式，原本之後每次 Flush 都等整幀 GPU 完成，
        // CPU 與 GPU 從此輪流執行）。這裡同樣可能取回提交失敗的例外，處理與 flush_covering 相同。
        const auto flush_explicit=[&](const std::shared_ptr<Identity>& context){
            d3d11_flush_covering(context,0);
            try{for(const auto& resource:bridge.live_shared_resources())context->native->graphics_wait_resource(resource);}
            catch(...){context->flush_ticket=0;throw;}
        };
        const auto count_direct=[&](const std::shared_ptr<Identity>& context,std::uint64_t draws,std::uint64_t dispatches){
            context->draws+=draws;context->dispatches+=dispatches;bridge.graphics_draws+=draws;bridge.graphics_dispatches+=dispatches;};
#include "d3d11_binding_helpers.inc"
        // 遮蔽查詢的可見度緩衝（8192 個 8 位元組槽位）只清零實際用到的範圍：Begin 先清第一段，繪製用到超出
        // 已清零範圍的槽位時再依序補清下一段。原本每次 Begin 都配置並寫入 64 KB（UE4 每幀上百個查詢）。
        // 清零與繪製走同一個提交順序；已清零位元組數在提交執行時更新，延遲 context 亦同。
        const auto visibility_zero=[&](const std::shared_ptr<Identity>& context,const std::shared_ptr<Identity>& query,const GraphicsView& view,std::uint32_t offset){
            static const std::vector<std::uint8_t> zero(4096);
            const auto first=query->query_fields->visibility_planned;
            if(offset<first || first>=65536)return;
            const auto count=static_cast<std::uint32_t>(std::min<std::uint64_t>(zero.size(),65536-first));
            query->query_fields->visibility_planned=first+count;
            auto chunk=view;chunk.first=first;chunk.count=count;
            submit(context,{[chunk](auto& native){native.graphics_write(chunk,std::span<const std::uint8_t>(zero.data(),chunk.count),0,0);}},false);
        };
        // 繪製時為進行中的遮蔽查詢分配可見度槽位。共用池只遞增游標（池建立時已清零，不必逐次清零），用完換新池並開新區段；
        // 其他查詢沿用每查詢緩衝與逐段清零。
        const auto assign_visibility=[&](const std::shared_ptr<Identity>& context,GraphicsDraw& draw){
            if(const auto pointer=binding(context,"Visibility")){
                auto query=object(pointer).identity;require(query->sequence<8192);
                if(query->query_fields->visibility_pooled)d3d11_pooled_visibility(bridge,*context,*query,draw);
                else{const auto slot=static_cast<std::uint32_t>(query->sequence++*8);visibility_zero(context,query,view_of(pointer),slot);
                    draw.visibility=query->resource;draw.visibility_offset=slot;}
            }
            // 管線統計的像素著色器呼叫數：沿用遮蔽查詢的共用池槽位（同一次繪製只有一個可見度槽位，兩種查詢共用）；沒有遮蔽查詢時自己分配。
            // 使用者遮蔽查詢用的是每查詢緩衝（延遲內容或池停用）時，這次繪製的像素數不計入。
            if(context->pipeline->pipeline_queries.empty())return;
            if(!draw.visibility && !context->context_type && d3d11_visibility_pool_enabled())d3d11_pooled_slot(bridge,*context,draw);
            for(auto it=context->pipeline->pipeline_queries.begin();it!=context->pipeline->pipeline_queries.end();){
                const auto found=bridge.objects.find_fast(*it);
                if(found==bridge.objects.end() || !found->second.identity || !found->second.identity->query_fields->query_active){it=context->pipeline->pipeline_queries.erase(it);continue;}
                if(draw.visibility && draw.visibility==context->query_fields->visibility_pool)d3d11_visibility_append(*found->second.identity,draw);
                ++it;
            }
        };
        const auto draw_state=[&](const std::shared_ptr<Identity>& context)->GraphicsDraw& {return d3d11_draw_state(bridge,context,D3D11DrawScope::All,symbol);};
#include "d3d11_display_helpers.inc"
#include "d3d11_graphics_swap_helpers.inc"
#include "d3d11_dxgi_handlers.inc"
#include "d3d11_display_handlers.inc"
#include "d3d11_deferred_handlers.inc"
#include "d3d11_reflection_handlers.inc"
#include "d3d11_class_handlers.inc"
        if(graphics_handled){}
        // 熱門方法排在最前面：鏈上的條件都依方法名稱互斥，順序不影響語義；UE 每幀約 4000 次完整路徑呼叫，原本每次要先比對約 300 個名稱。
        else if(symbol=="Begin" || symbol=="End" || symbol=="GetData"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context),query=object(arg(1)).identity;require(query->device==context->device && query->query_size);const auto type=word(query->desc,0);
            if(symbol=="Begin"){
                require(binding(context,"Predicate")!=arg(1));require(type!=0 && type!=2 && !query->query_fields->query_active);query->query_fields->query_active=true;query->query_fields->query_ready=false;query->sequence=0;
                if(type==4){
                    // 管線統計：Begin 時在命令執行緒取計數快照；像素著色器呼叫數由之後每次繪製的可見度槽位加總。
                    auto stats=context->pipeline->pipeline_statistics;query->query_fields->visibility_segments.clear();
                    submit(context,{[query,stats](auto& native){native.graphics_post([query,stats](auto&){query->query_fields->query_statistics->begin=*stats;});}},false);
                    context->pipeline->pipeline_queries.push_back(arg(1));}
                if(type>=6){auto stats=context->pipeline->stream_statistics;submit(context,{[query,stats](auto& native){native.graphics_post([query,stats](auto&){query->query_fields->stream_begin=*stats;});}},false);}
                if(type==1 || type==5){require(!binding(context,"Visibility"));submit(context,{[query](auto&){query->query_fields->query_ready=false;}},false);
                    query->query_fields->visibility_pooled=!context->context_type && d3d11_visibility_pool_enabled();query->query_fields->visibility_segments.clear();
                    // 立即內容的遮蔽查詢與遮蔽判定述詞都用共用池（結果只由 GetData 讀取），建立時不配置每查詢緩衝；有的引擎一次建立數萬個述詞，
                    // 每個 64 KiB 就是 GB 等級。延遲內容等其他用途在第一次 Begin 時補配置。
                    if(!query->query_fields->visibility_pooled && !query->resource){GraphicsResourceDesc resource;resource.width=65536;query->resource=context->native->graphics_resource(resource);}
                    if(!query->query_fields->visibility_pooled){const auto view=view_of(arg(1));query->query_fields->visibility_planned=0;visibility_zero(context,query,view,0);}
                    bind_one(context,"Visibility",arg(1));}
            }else if(symbol=="End"){
                require(binding(context,"Predicate")!=arg(1));require(type==0 || type==2 || query->query_fields->query_active);query->query_fields->query_active=false;query->query_fields->query_ready=false;query->query_fields->query_issued=true;query->query_fields->query_fence.reset();query->query_fields->query_timestamp.reset();query->query_fields->query_polls=0;query->query_fields->query_end_ticket=0;const auto sequence=query->sequence;
                // 事件查詢：提交後取完成旗標，GetData 輪詢旗標。Chromium／ANGLE 以此當 fence，每幀數十次；
                // 同步等待 GPU 閒置會把 GPU 程序卡在每次 End（Steam 實測每次約 0.4 ms）。
                static const bool trace_state=std::getenv("X64ARM_TRACE_GRAPHICS_STATE")!=nullptr;
                if(trace_state){static std::array<std::uint32_t,8> ends{};if(type<ends.size() && ++ends[type]%500==1)std::fprintf(stderr,"[d3d11_query_end] type=%u count=%u\n",type,ends[type]);}
                // End 的命令序號在執行端記錄：延遲內容的 End 於 ExecuteCommandList 重播時才排入立即內容的命令佇列。
                if(type==0){submit(context,{[query](auto& native){std::fill(query->query_fields->query_data.begin(),query->query_fields->query_data.end(),0);put_word(query->query_fields->query_data,0,1);query->query_fields->query_fence=native.graphics_fence_pending();query->query_fields->query_end_ticket=native.graphics_ticket();}},false);}
                // 時間戳與 disjoint：在提交點記錄 GPU 時間戳，GetData 輪詢完成旗標後填入。
                else if(type==2 || type==3){submit(context,{[query](auto& native){std::fill(query->query_fields->query_data.begin(),query->query_fields->query_data.end(),0);query->query_fields->query_timestamp=native.graphics_timestamp_future();query->query_fields->query_end_ticket=native.graphics_ticket();}},false);}
                // 遮蔽／遮蔽判定：原本在 End 同步 flush 並讀回（UE4 每秒上百次、每次等 GPU 約 0.4 ms），
                // 改為提交後取完成旗標，GetData 看到旗標完成才讀回累加；型別 6／7 仍走同步統計。
                else if(type==1 || type==5){submit(context,{[query,sequence](auto& native){std::fill(query->query_fields->query_data.begin(),query->query_fields->query_data.end(),0);query->query_fields->query_pending_sequence=sequence;query->query_fields->query_fence=native.graphics_fence_pending();query->query_fields->query_end_ticket=native.graphics_ticket();}},false);}
                // 管線統計：End 的計數快照與可見度槽位都在提交順序內；GetData 看到完成旗標才加總，不同步等待 GPU。
                else if(type==4){
                    std::erase(context->pipeline->pipeline_queries,arg(1));
                    submit(context,{[query,stats=context->pipeline->pipeline_statistics](auto& native){native.graphics_post([query,stats](auto&){query->query_fields->query_statistics->end=*stats;});
                        std::fill(query->query_fields->query_data.begin(),query->query_fields->query_data.end(),0);query->query_fields->query_fence=native.graphics_fence_pending();query->query_fields->query_end_ticket=native.graphics_ticket();}},false);}
                else submit(context,{[query,type,sequence,stats=context->pipeline->stream_statistics](auto& native){
                    native.graphics_flush(true);std::fill(query->query_fields->query_data.begin(),query->query_fields->query_data.end(),0);
                    if(type==2){const auto stamp=native.graphics_timestamp();std::memcpy(query->query_fields->query_data.data(),&stamp.ticks,8);}
                    else if(type==3){const auto stamp=native.graphics_timestamp();std::memcpy(query->query_fields->query_data.data(),&stamp.frequency,8);put_word(query->query_fields->query_data,8,stamp.disjoint?1U:0U);}
                    else if(type==1 || type==5){const auto samples=native.graphics_read(GraphicsView{query->resource});std::uint64_t total=0;for(unsigned i=0;i<sequence;++i){std::uint64_t value=0;std::memcpy(&value,samples.data()+i*8,8);total+=value;}if(type==5)put_word(query->query_fields->query_data,0,total?1:0);else std::memcpy(query->query_fields->query_data.data(),&total,8);}
                    // 型別 6／7 與 8／12（串流 0）用同一組計數；串流輸出只支援串流 0（多串流在轉譯時拒絕），串流 1～3 的寫入與需求都是 0。
                    if(type>=6){const unsigned stream=type>=12?type-12:type>=8?type-8:0;const bool predicate=type==7 || type>=12;
                        const auto written=stream?0:stats->written-query->query_fields->stream_begin.written,needed=stream?0:stats->needed-query->query_fields->stream_begin.needed;
                        if(predicate)put_word(query->query_fields->query_data,0,written<needed);else {std::memcpy(query->query_fields->query_data.data(),&written,8);std::memcpy(query->query_fields->query_data.data()+8,&needed,8);}}
                    query->query_fields->query_ready=true;
                }},false);
                if(type==1 || type==5)bind_one(context,"Visibility",0);
            }else {require(!context->context_type);
                // 尚未發出（建立後沒有 End 過）或仍在 Begin／End 之間的查詢沒有結果可等：回 DXGI_ERROR_INVALID_CALL，不是 S_FALSE。
                // 仁王的渲染執行緒第一幀就輪詢前幾幀用的計時查詢（從未 End），以「回傳 S_FALSE 就再等」的迴圈等待；回 S_FALSE 會永遠等不到。
                if(!query->query_fields->query_issued || query->query_fields->query_active){result=0x887a0001U;}
                else result=d3d11_read_issued_query(memory,context,query,type,arg);
            }
        }
        else if(symbol.size()>2 && (symbol.starts_with("VS") || symbol.starts_with("PS") || symbol.starts_with("GS") || symbol.starts_with("HS") || symbol.starts_with("DS") || symbol.starts_with("CS")) && (symbol.substr(2).starts_with("Set") || symbol.substr(2).starts_with("Get"))){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);const auto stage=stage_index(symbol);const auto what=std::string(symbol.substr(5));const auto name=stage_names[stage]+what;const bool set=symbol.substr(2).starts_with("Set");
            if(what=="Shader"){
                const auto instances_name=stage_names[stage]+"ClassInstances";
                if(set){
                    require(u32(3)<=256 && (!u32(3) || arg(2)));std::vector<std::uint64_t> instances(u32(3));
                    const auto shader=arg(1)?object(arg(1)).identity:std::shared_ptr<Identity>{};
                    if(shader)require(d3d11_shader_bindable(*context,*shader,object(arg(1)).kind,stage,u32(3)));
                    for(unsigned i=0;i<u32(3);++i){instances[i]=memory.load(GuestAddress{arg(2)+i*pointer_size},pointer_bits);const auto instance=typed(instances[i],Kind::ClassInstance);require(shader && binding(instance,"ClassLinkage")==binding(shader,"ClassLinkage"));}
                    bind(context,instances_name,0,instances,256);
                    // bind 已確保至少有這次設定的槽位；釋放 class instance 不改動 context 的 bindings 結構，可直接走訪同一向量。
                    for(auto& slots=context->bindings[instances_name];auto& slot:std::span(slots).subspan(u32(3)))if(const auto old=slot){slot=0;if(!context->weak_bindings)release_binding(*context,instances_name,old);}
                    bind_one(context,name,arg(1));
                }else{
                    const auto pointer=binding(context,name);if(arg(1)){if(pointer)hold(pointer);write_pointer(arg(1),pointer);}
                    const auto shader=pointer?object(pointer).identity:std::shared_ptr<Identity>{};const auto count=shader && shader->reflection_fields.peek().reflection?shader->reflection_fields.peek().reflection->interface_slots:0U;
                    if(arg(3)){const auto capacity=static_cast<unsigned>(memory.load(GuestAddress{arg(3)},32));if(arg(2))for(unsigned i=0;i<std::min(capacity,count);++i){const auto instance=binding(context,instances_name,i);if(instance)hold(instance);write_pointer(arg(2)+i*pointer_size,instance);}memory.store(GuestAddress{arg(3)},32,count);}
                }
            }
            else {const auto limit=what=="ConstantBuffers"?14U:what=="Samplers"?16U:what=="UnorderedAccessViews"?8U:128U;require(u32(1)<=limit && u32(2)<=limit-u32(1));if(set){
                const auto kind=what=="ConstantBuffers"?Kind::BufferObject:what=="Samplers"?Kind::Sampler:what=="UnorderedAccessViews"?Kind::Unordered:Kind::ShaderResource;
                auto values=read_views(arg(3),u32(2),kind,context);
                if(what=="ShaderResources")for(auto& value:values)if(value && outputs_conflict(context,value))value=0;
                if(what=="UnorderedAccessViews"){
                    if(nonconflicting(values)){const auto counts=counter_values(values,arg(4));
                        for(auto pointer:values)if(pointer)hold(pointer);
                        remove_conflicts(context,values,{});bind(context,name,u32(1),values,limit);
                        for(auto pointer:values)if(pointer)release(pointer);reset_counters(context,counts);
                    }
                    else bridge.last_error="重疊的 CS UAV 綁定已拒絕";
                }else{bind(context,name,u32(1),values,limit);
                    if(what=="ConstantBuffers")d3d11_reset_constant_ranges(*context,stage,u32(1),u32(2));}
            }else get_views(context,name,u32(1),u32(2),arg(3));}
        }
        else if((symbol=="CopyResource" || symbol=="CopySubresourceRegion" || symbol=="UpdateSubresource" || symbol=="Map" || symbol=="Unmap") && object(arg(1)).identity->resource){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context),resource=object(arg(1)).identity;require(resource->device==context->device);
            StagingFence staging_fence;
            if(symbol!="Map"){
                const auto source=symbol=="CopyResource" || symbol=="CopySubresourceRegion"?object(arg(symbol=="CopyResource"?2:6)).identity:nullptr;
                staging_fence.arm(context,resource,source);
            }
            if(symbol=="CopyResource" || symbol=="CopySubresourceRegion" || symbol=="UpdateSubresource"){drop_persistent(resource);resource->pristine=false;resource->repeated_update.forget();}
            if(symbol=="CopyResource" || symbol=="CopySubresourceRegion"){const bool full=symbol=="CopyResource";auto source=object(arg(full?2:6)).identity;require(source->device==context->device && bool(source->resource));const auto& d=resource->resource->desc;const auto& s=source->resource->desc;if(std::getenv("X64ARM_TRACE_GRAPHICS_STATE"))std::fprintf(stderr,"[d3d11_copy] %.*s dst=%u/%u/%u/%u/%u/%u/%u/%u src=%u/%u/%u/%u/%u/%u/%u/%u\n",static_cast<int>(symbol.size()),symbol.data(),d.dimension,d.width,d.height,d.depth,d.levels,d.layers,d.format,d.samples,s.dimension,s.width,s.height,s.depth,s.levels,s.layers,s.format,s.samples);require(d.dimension==s.dimension && d.samples==s.samples && copy_compatible(d.format,s.format));if(full){require(resource->subresource_maps.empty() && source->subresource_maps.empty());require(d.width==s.width && d.height==s.height && d.depth==s.depth && d.levels==s.levels && d.layers==s.layers);for(unsigned i=0;i<d.levels*d.layers;++i){const auto dst=subresource(resource,i),src=subresource(source,i);submit(context,{[dst,src](auto& native){native.graphics_copy(dst,src,{0,0,0},{});}});}}else{require(!resource->subresource_maps.contains(u32(2)) && !source->subresource_maps.contains(u32(7)));std::array<std::uint32_t,6> box{};if(arg(8)){const auto values=bytes32(arg(8),6);std::copy(values.begin(),values.end(),box.begin());}const auto dst=subresource(resource,u32(2)),src=subresource(source,u32(7));const std::array origin{u32(3),u32(4),u32(5)};submit(context,{[dst,src,origin,box](auto& native){native.graphics_copy(dst,src,origin,box);}});}}
            else if(symbol=="UpdateSubresource"){
                require(!resource->subresource_maps.contains(u32(2)));auto view=subresource(resource,u32(2));const auto& d=resource->resource->desc;
                std::array<std::uint32_t,6> box{0,0,0,d.dimension==1?d.width:std::max(1U,d.width>>view.level),std::max(1U,d.height>>view.level),std::max(1U,d.depth>>view.level)};
                if(arg(3)){const auto values=bytes32(arg(3),6);std::copy(values.begin(),values.end(),box.begin());}
                // 空 box 是規範中的 no-op，不能讀取 pSrcData；非空區域保留其外部的既有像素。
                if(box[0]<box[3] && box[1]<box[4] && box[2]<box[5]){
                    const auto update_require=[&](bool value,const char* what){
                        if(!value)throw D3D11CallRejected(std::string("D3D11 UpdateSubresource ")+what+"：dimension="+std::to_string(d.dimension)+" format="+std::to_string(d.format)+" size="+std::to_string(d.width)+"x"+std::to_string(d.height)+"x"+std::to_string(d.depth)+" level="+std::to_string(view.level)+" bind="+std::to_string(d.bind)+
                            " box="+std::to_string(box[0])+","+std::to_string(box[1])+","+std::to_string(box[2])+","+std::to_string(box[3])+","+std::to_string(box[4])+","+std::to_string(box[5])+" row="+std::to_string(u32(5))+" image="+std::to_string(u32(6)));
                    };
                    // 小於一個區塊的 BC mip 實體上佔完整 4×4 區塊，區塊對齊的大小要裁回 mip 的邏輯大小（與複製相同）。
                    if(d.dimension!=1 && graphics_format_bc_family(d.format)){
                        const auto mip_width=std::max(1U,d.width>>view.level),mip_height=std::max(1U,d.height>>view.level);
                        if(box[3]>mip_width && box[3]<=((mip_width+3U)&~3U))box[3]=mip_width;
                        if(box[4]>mip_height && box[4]<=((mip_height+3U)&~3U))box[4]=mip_height;
                    }
                    update_require(box[3]<=(d.dimension==1?d.width:std::max(1U,d.width>>view.level)) && box[4]<=std::max(1U,d.height>>view.level) && box[5]<=std::max(1U,d.depth>>view.level),"區域超出子資源");
                    update_require(!(d.dimension==1 && (d.bind&4) && arg(3)) || (partial_constant_update && !(box[0]&15U) && !(box[3]&15U)),"常數緩衝區部分更新不合法");
                    const auto w=box[3]-box[0],h=box[4]-box[1],z=box[5]-box[2];
                    const auto pitch=d.dimension==1?std::array{w,h}:graphics_format_pitch(d.format,w,h);const auto line=pitch[0];
                    // 只有一列時來源列距沒有作用，呼叫端可以傳 0。
                    const auto row=d.dimension==1?w:(u32(5)?u32(5):pitch[1]==1?line:0U),image=d.dimension==1?w:u32(6);
                    update_require(row>=line && (z==1 || image>=std::uint64_t{row}*pitch[1]),"來源列距不足");
                    const auto size=std::uint64_t{image}*(z-1)+std::uint64_t{row}*(pitch[1]-1)+line;require(size<=512*1024*1024);
                    const bool region=arg(3)!=0;
                    if(d3d11_direct_upload_enabled() && direct_submit(context)){
                        std::vector<std::uint8_t> storage;
                        const auto data=d3d11_upload_bytes(memory,arg(4),static_cast<std::size_t>(size),storage,true);
                        if(region)context->native->graphics_write_region(view,data,row,image,box);
                        else context->native->graphics_write(view,data,row,image);
                    }else{
                        // 延遲錄製與條件繪製保留獨立快照，命令可以重播多次。
                        submit(context,{[view,data=read_bytes(memory,arg(4),static_cast<std::size_t>(size)),row,image,box,region](auto& native){
                            if(region)native.graphics_write_region(view,data,row,image,box);else native.graphics_write(view,data,row,image);
                        }});
                    }
                }
            }
            else if(symbol=="Map"){const auto& d=resource->resource->desc;const auto usage=word(resource->desc,d.dimension==1?4:d.dimension==2?16:d.dimension==4?20:28),access=word(resource->desc,d.dimension==1?12:d.dimension==2?24:d.dimension==4?28:36);const auto type=u32(3);require(!resource->offered && !resource->subresource_maps.contains(u32(2)) && type>=1 && type<=5 && !(u32(4)&~0x100000U) && ((usage==3 && type<=3) || (usage==2 && type>=2)) && (!(type==1 || type==3) || (access&0x20000)) && (!(type>=2) || (access&0x10000)));auto view=subresource(resource,u32(2));
                // D3D11_MAP_FLAG_DO_NOT_WAIT：GPU 仍在存取（命令尚在串流佇列，或最後一次存取的完成旗標未觸發）時不等待，回 DXGI_ERROR_WAS_STILL_DRAWING。
                // 佇列只看呼叫者是串流擁有者的情況（其他執行緒的 Map 已先排空佇列）。
                bool still_drawing=false;
                if((u32(4)&0x100000U) && type<=3 && !context->context_type){
                    still_drawing=resource->gpu_fence && !resource->gpu_fence->load(std::memory_order_acquire);
                    if(!still_drawing && d3d11_stream_ && arg(0)==d3d11_stream_->context.load(std::memory_order_relaxed) && state.gs_base==d3d11_stream_->owner.load(std::memory_order_relaxed))
                        if(const auto pending=d3d11_stream_->pending.find(arg(1));pending!=d3d11_stream_->pending.end())
                            still_drawing=d3d11_stream_->tail.load(std::memory_order_acquire)<pending->second;
                }
                // 回 WAS_STILL_DRAWING 時送出待提交的命令（不等待，與 Flush／GetData 相同），客體輪詢才會看到完成；驅動在這種情況同樣會自行提交。
                if(still_drawing){result=0x887A000AU;if(arg(5))write_pointer(arg(5),0);context->native->graphics_flush(false);}else{
                // STAGING 資源的寫入型對應（D3D11_MAP_WRITE）同樣保留區塊：staging 的內容只會被 CPU 的 Map 或以它為目的的 Copy*／Update* 改寫，
                // 後者會使區塊失效（drop_persistent），所以上次 Unmap 上傳的區塊就是目前內容。之後的 WRITE 對應直接回同一區塊，不讀回 GPU、
                // 不配置 heap，Map／Unmap 都可在 worker 完成（見 d3d11_local_eligible）。Control 的紋理串流每輪約 26 萬次 staging
                // Create→Map(WRITE)→Unmap，重複使用的 staging 緩衝每次 Map 還要同步讀回。X64ARM_D3D11_STAGING_PERSISTENT=0 關閉。
                const bool staging_write=d3d11_staging_persistent_enabled() && persistent_maps_enabled && usage==3 && type==2 && !context->context_type && !resource->deferred_staging_write;
                // READ_WRITE 會經另一個區塊改寫內容：先讓保留的區塊失效。
                if(usage==3 && type==3)if(const auto old=resource->persistent_maps.find(u32(2));old!=resource->persistent_maps.end()){
                    if(!keep_block(old->second.pointer,old->second.size) && !free_heap(memory,old->second.pointer,state))throw HostCallFault("D3D11 持久映射記憶體已被客體破壞");
                    std::erase(resource->allocations,old->second.pointer);resource->persistent_maps.erase(old);
                }
                const bool persistent=(persistent_maps_enabled && usage==2 && (type==4 || type==5) && !context->context_type) || staging_write;
                // DISCARD 免複製更名（見 D3D11DiscardAliasPool）：取一個配對當作這次的區塊，persistent_maps[0] 改指向它。
                // 串流擁有者執行緒上合於前端路徑的緩衝維持前端路徑（複製進快照環，不離開客體）；資源一旦進入更名模式就一律更名。
                const bool front_caller=d3d11_stream_front_map_enabled() && d3d11_stream_ && persistent && type==4 && discard_enabled && !u32(2) && !u32(4) && d.dimension==1 &&
                    d.width<=D3D11CommandStream::snapshot_item_limit && arg(0)==d3d11_stream_->context.load(std::memory_order_relaxed) &&
                    d3d11_stream_producer(*d3d11_stream_,x86_?state.fs_base:state.gs_base);
                if(persistent && type==4 && discard_enabled && !u32(2) && (resource->rename_current || (d3d11_discard_alias_enabled() && d3d11_discard_alias_resource(*resource)))){
                    auto& pool=*bridge.discard_aliases;
                    const bool wanted=d3d11_discard_alias_enabled() && d3d11_discard_alias_resource(*resource) && (resource->rename_current || !front_caller);
                    D3D11DiscardAliasPool::Pair pair;bool taken=wanted && take_alias_pair(context->native,d.width,pair);
                    const auto old=resource->persistent_maps.find(0U);
                    if(taken && old!=resource->persistent_maps.end() && !resource->rename_current){
                        // 從複製模式切換：原本的 heap 區塊交回保留清單；worker 不能釋放 heap，放不進清單時這次維持複製。
                        if(!keep_block(old->second.pointer,old->second.size)){
                            if(graphics_local()){pool.put(std::move(pair));taken=false;}
                            else if(!free_heap(memory,old->second.pointer,state))throw HostCallFault("D3D11 持久映射記憶體已被客體破壞");
                        }
                        if(taken){
                            std::erase(resource->allocations,old->second.pointer);resource->persistent_maps.erase(old);
                            if(d3d11_stream_){const std::lock_guard lock(d3d11_stream_->front_dropped_mutex);d3d11_stream_->front_dropped.push_back(resource->root);d3d11_stream_->front_epoch.fetch_add(1,std::memory_order_release);}
                        }
                    }
                    if(taken){
                        const bool first=!resource->persistent_maps.contains(0U);
                        resource->persistent_maps.insert_or_assign(0U,Identity::PersistentMap{pair.address,d.width});
                        resource->rename_current=std::make_shared<D3D11DiscardAliasLease>(std::move(pair),bridge.discard_aliases);resource->rename_adopted=false;
                        pool.renames.fetch_add(1,std::memory_order_relaxed);
                        if(first && d3d11_stream_)d3d11_stream_->update_epoch.fetch_add(1,std::memory_order_release);
                    }else if(resource->rename_current){
                        // 取不到配對（總量用完）或資格已失效：退回複製模式，下面照常取 heap 區塊。
                        resource->persistent_maps.erase(0U);resource->rename_current=nullptr;resource->rename_adopted=false;pool.fallbacks.fetch_add(1,std::memory_order_relaxed);
                    }
                }
                const auto kept=persistent?resource->persistent_maps.find(u32(2)):resource->persistent_maps.end();
                std::uint64_t pointer=0;std::size_t mapped_size=0;
                if(kept!=resource->persistent_maps.end()){pointer=kept->second.pointer;mapped_size=kept->second.size;}
                else{
                    // WRITE_DISCARD 的內容未定義，不必清零或讀回：UE 每幀十多次第一次對應動態緩衝，清零占這段服務大部分時間。
                    static const bool map_zero=[] {const auto* value=std::getenv("X64ARM_D3D11_MAP_ZERO");return value && std::string_view(value)=="1";}();
                    if(type==4 && discard_enabled && !context->context_type){
                        const auto pitch=d.dimension==1?std::array{d.width,1U}:graphics_format_pitch(d.format,std::max(1U,d.width>>view.level),std::max(1U,d.height>>view.level));const auto size=std::uint64_t{pitch[0]}*pitch[1]*std::max(1U,d.depth>>view.level);require(size<=512U*1024U*1024U);
                        mapped_size=static_cast<std::size_t>(size);
                        // 先取同大小的保留區塊（worker 只能從這裡取，d3d11_local_eligible 已核對）；內容未定義，與 WRITE_DISCARD 語義相同。
                        if(const auto reuse=bridge.map_blocks.find(mapped_size);reuse!=bridge.map_blocks.end() && !reuse->second.empty()){
                            pointer=reuse->second.back();reuse->second.pop_back();bridge.map_block_bytes-=mapped_size;
                        }else if(graphics_local())throw std::bad_alloc{};
                        else pointer=allocate_heap(memory,mapped_size);
                        if(!pointer)throw std::bad_alloc{};resource->allocations.push_back(pointer);
                        if(map_zero)memory.write(GuestAddress{pointer},std::vector<std::uint8_t>(mapped_size));
                    }else if(resource->pristine && type<=3 && usage==3){
                        // 從未被寫入的 staging 資源：回零填區塊（內容未定義），不同步讀回 GPU。寫入型 Map 之後由 Unmap 上傳，內容不再未定義。
                        const auto pitch=d.dimension==1?std::array{d.width,1U}:graphics_format_pitch(d.format,std::max(1U,d.width>>view.level),std::max(1U,d.height>>view.level));
                        const auto size=std::uint64_t{pitch[0]}*pitch[1]*std::max(1U,d.depth>>view.level);require(size && size<=512U*1024U*1024U);
                        mapped_size=static_cast<std::size_t>(size);
                        // 寫入型對應先取同大小的保留區塊（worker 只能從這裡取，d3d11_local_eligible 已核對）。
                        if(const auto reuse=bridge.map_blocks.find(mapped_size);staging_write && d3d11_map_block_reuse_enabled() && reuse!=bridge.map_blocks.end() && !reuse->second.empty()){
                            pointer=reuse->second.back();reuse->second.pop_back();bridge.map_block_bytes-=mapped_size;if(graphics_local())++bridge.worker_staging_maps;
                            bridge.note('M',pointer,mapped_size,graphics_local(),x86_?state.fs_base:state.gs_base);
                        }else if(graphics_local())throw std::bad_alloc{};
                        else pointer=allocate_heap(memory,mapped_size);
                        if(!pointer)throw std::bad_alloc{};
                        resource->allocations.push_back(pointer);memory.fill(GuestAddress{pointer},0,mapped_size);
                        if(type!=1)resource->pristine=false;
                    }else{
                        // 最後一次 GPU 存取已完成的 staging 緩衝直接讀（不必等命令執行緒排空）；其他照舊同步讀回。
                        auto data=resource->gpu_fence && resource->gpu_fence->load(std::memory_order_acquire)?context->native->graphics_read_completed(view):context->native->graphics_read(view);
                        if(type==4)std::fill(data.begin(),data.end(),0);
                        pointer=allocate_heap(memory,data.size());if(!pointer)throw std::bad_alloc{};resource->allocations.push_back(pointer);memory.write(GuestAddress{pointer},data);mapped_size=data.size();
                    }
                    if(persistent){
                        resource->persistent_maps.emplace(u32(2),Identity::PersistentMap{pointer,mapped_size});
                        // 新的持久映射：命令串流快取的可排入更新大小要重新核對（協調者本地路徑原本在 d3d11_stream_coordinated 遞增）。
                        if(d3d11_stream_)d3d11_stream_->update_epoch.fetch_add(1,std::memory_order_release);
                    }
                }
                resource->subresource_maps.emplace(u32(2),Identity::SubresourceMap{pointer,mapped_size,type});write_pointer(arg(5),pointer);const auto pitch=d.dimension==1?std::array{d.width,1U}:graphics_format_pitch(d.format,std::max(1U,d.width>>view.level),std::max(1U,d.height>>view.level));memory.store(GuestAddress{arg(5)+pointer_size},32,pitch[0]);memory.store(GuestAddress{arg(5)+pointer_size+4},32,pitch[0]*pitch[1]);
                // 下一次起走串流的前端路徑：資格與完整路徑相同的持久 WRITE_DISCARD。這次的 Unmap 仍走一般路徑。
                {const bool front_map=d3d11_stream_front_map_enabled() && !resource->rename_current;
                    if(front_map && d3d11_stream_ && persistent && type==4 && discard_enabled && !u32(2) && !u32(4) && mapped_size<=D3D11CommandStream::snapshot_item_limit &&
                       arg(0)==d3d11_stream_->context.load(std::memory_order_relaxed) && (x86_?state.fs_base:state.gs_base)==d3d11_stream_->owner.load(std::memory_order_relaxed))
                        if(auto* const front=d3d11_stream_->front_maps.insert(arg(1))){
                            const auto pending=d3d11_stream_->pending.find(arg(1));
                            front->pointer=pointer;front->size=static_cast<std::uint32_t>(mapped_size);front->row=pitch[0];front->depth=pitch[0]*pitch[1];front->mapped=0;
                            front->pending=pending!=d3d11_stream_->pending.end()?pending->second:0;
                        }
                    // 共用生產者模式：表只在生產端的鎖內存取，這裡只登記候選（見 D3D11CommandStream::front_added）。
                    if(front_map && d3d11_stream_ && d3d11_stream_->shared.load(std::memory_order_relaxed) && persistent && type==4 && discard_enabled && !u32(2) && !u32(4) &&
                       mapped_size<=D3D11CommandStream::snapshot_item_limit && arg(0)==d3d11_stream_->context.load(std::memory_order_relaxed)){
                        const std::lock_guard lock(d3d11_stream_->front_dropped_mutex);
                        d3d11_stream_->front_added.push_back({arg(1),pointer,static_cast<std::uint32_t>(mapped_size),pitch[0],pitch[0]*pitch[1]});
                        d3d11_stream_->front_epoch.fetch_add(1,std::memory_order_release);
                    }}}}
            else {
                // 前端路徑的對應只記在串流的擁有者私有表；別的執行緒來 Unmap（客體自行同步，擁有者此刻不在呼叫中）時轉回物件上再走一般流程。
                // 共用生產者模式不走這裡：前端對應的 Unmap 一律先經入口（持生產端的鎖）處理，完整服務則在全停時整批轉回。
                if(!u32(2) && d3d11_stream_ && !d3d11_stream_->shared.load(std::memory_order_relaxed) && !resource->subresource_maps.contains(0U)){
                    if(auto* const front=d3d11_stream_->front_maps.find(arg(1));front && front->mapped){
                        resource->subresource_maps.emplace(0U,Identity::SubresourceMap{front->pointer,front->size,4U});front->mapped=0;
                    }
                }
                const auto found=resource->subresource_maps.find(u32(2));
                if(found==resource->subresource_maps.end()){
                    // 只在契約失敗時保存映射交接狀態；正常 Map／Unmap 不加入逐筆追蹤。
                    std::ostringstream error;error<<"D3D11 Unmap 找不到 Map：context=0x"<<std::hex<<arg(0)<<" resource=0x"<<arg(1)<<" identity=0x"<<resource->root
                        <<" subresource=0x"<<u32(2)<<" device=0x"<<resource->device<<" maps="<<std::dec<<resource->subresource_maps.size()<<" persistent="<<resource->persistent_maps.size()
                        <<" dimension="<<resource->resource->desc.dimension<<" width="<<resource->resource->desc.width<<" height="<<resource->resource->desc.height<<" format="<<resource->resource->desc.format;
                    if(d3d11_stream_){auto& stream=*d3d11_stream_;error<<" stream_context=0x"<<std::hex<<stream.context.load()<<" stream_owner=0x"<<stream.owner.load()<<" caller=0x"<<(x86_?state.fs_base:state.gs_base);
                        if(const auto* front=stream.front_maps.find(arg(1)))error<<" front_mapped="<<std::dec<<front->mapped<<" front_pointer=0x"<<std::hex<<front->pointer;else error<<" front=missing";}
                    throw D3D11CallRejected(error.str());
                }
                const auto mapping=found->second;if(mapping.type!=1){const auto view=subresource(resource,u32(2));
                    const auto kept_map=resource->persistent_maps.find(u32(2));const bool persistent=kept_map!=resource->persistent_maps.end() && kept_map->second.pointer==mapping.pointer;
                    // 持久區塊直接以短期唯讀視圖上傳，不另複製一份；視圖只在本次呼叫內使用。
                    // 免複製更名：應用程式已直接寫進配對的記憶體，請後端把別名緩衝換成目前內容；之後的 NO_OVERWRITE 寫的就是後端內容，不必上傳。
                    bool uploaded=false;
                    if(persistent && !u32(2) && resource->rename_current && mapping.pointer==resource->rename_current->pair.address && !context->context_type){
                        if(mapping.type==4){
                            resource->rename_adopted=!resource->rename_blocked && context->native->graphics_adopt_alias(view,resource->rename_current->pair.alias,resource->rename_current);
                            uploaded=resource->rename_adopted;
                        }else if(mapping.type==5)uploaded=resource->rename_adopted;
                    }
                    if(!uploaded){
                    std::vector<std::uint8_t> copied;
                    const auto data=d3d11_upload_bytes(memory,mapping.pointer,mapping.size,copied,persistent || d3d11_direct_upload_enabled());
                    if(mapping.type<bridge.unmap_calls.size()){++bridge.unmap_calls[mapping.type];bridge.unmap_bytes[mapping.type]+=data.size();}
                    if(mapping.type==4 && discard_enabled && !context->context_type)context->native->graphics_write_discard(view,data,0,0);
                    else if(mapping.type==5 && persistent)context->native->graphics_write_no_overwrite(view,data,0,0);
                    else context->native->graphics_write(view,data,0,0);}}const auto kept=resource->persistent_maps.find(u32(2));if(kept==resource->persistent_maps.end() || kept->second.pointer!=mapping.pointer){require(free_heap(memory,mapping.pointer,state));std::erase(resource->allocations,mapping.pointer);}resource->subresource_maps.erase(found);}
        }
        else if(symbol=="IASetInputLayout" || symbol=="IAGetInputLayout" || symbol=="RSSetState" || symbol=="RSGetState"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);const std::string name=symbol.starts_with("IA")?"Layout":"Raster";if(symbol.find("Set")!=symbol.npos){static const bool trace_layout=std::getenv("X64ARM_TRACE_D3D11_LAYOUT")!=nullptr;if(trace_layout && symbol=="IASetInputLayout")std::fprintf(stderr,"[d3d11_layout] set full context=%p value=%llx\n",static_cast<void*>(context.get()),static_cast<unsigned long long>(arg(1)));bind_one(context,name,arg(1));}else{auto ptr=binding(context,name);if(ptr)hold(ptr);write_pointer(arg(1),ptr);}
        }
        else if(symbol=="OMSetRenderTargets" || symbol=="OMGetRenderTargets" || symbol=="OMSetRenderTargetsAndUnorderedAccessViews" || symbol=="OMGetRenderTargetsAndUnorderedAccessViews"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);const bool extended=symbol.find("Unordered")!=symbol.npos,set=symbol.starts_with("OMSet");
            // 沒有要設定的 UAV 時起始槽位不具意義（可小於 render target 數），也不會與既有 render target 重疊。
            const auto rt_count=u32(1),uav_count=extended?u32(5):0U,start=uav_count?u32(4):8U;
            if(!set){require(rt_count<=8 && start<=8 && uav_count<=8-start);get_views(context,"Targets",0,rt_count,arg(2));get_views(context,"Depth",0,1,arg(3));if(extended)get_views(context,"PSUnorderedAccessViews",start,uav_count,arg(6));}
            else if((rt_count==UINT32_MAX || rt_count<=8) && (uav_count==UINT32_MAX || (start<=8 && uav_count<=8-start)) &&
                    (rt_count==UINT32_MAX || uav_count==UINT32_MAX || start>=rt_count)){
                const bool keep_rt=rt_count==UINT32_MAX,keep_uav=uav_count==UINT32_MAX;
                std::array<std::uint64_t,8> targets{},unordered{};std::uint64_t depth=0;
                if(keep_rt){for(unsigned i=0;i<8;++i)targets[i]=binding(context,"Targets",i);depth=binding(context,"Depth");}
                else {const auto views=read_views(arg(2),rt_count,Kind::RenderTarget,context);std::copy(views.begin(),views.end(),targets.begin());depth=arg(3);if(depth)require(typed(depth,Kind::DepthView)->device==context->device);}
                auto requested=keep_uav?std::vector<std::uint64_t>{}:read_views(extended?arg(6):0,uav_count,Kind::Unordered,context);
                if(keep_uav){for(unsigned i=0;i<8;++i)unordered[i]=binding(context,"PSUnorderedAccessViews",i);}
                else std::copy(requested.begin(),requested.end(),unordered.begin()+start);
                std::vector<std::uint64_t> fresh;if(!keep_rt){fresh.assign(targets.begin(),targets.end());fresh.push_back(depth);}fresh.insert(fresh.end(),requested.begin(),requested.end());
                if(nonconflicting(fresh) && target_dimensions(targets,depth)){
                    const auto counts=counter_values(requested,extended && !keep_uav?arg(7):0);
                    if(keep_rt && !keep_uav)for(unsigned i=0;i<8;++i)if(i>=start || std::any_of(requested.begin(),requested.end(),[&](auto view){return overlaps(targets[i],view);}))targets[i]=0;
                    if(keep_uav && !keep_rt)for(unsigned i=0;i<8;++i)if(i<rt_count || std::any_of(fresh.begin(),fresh.end(),[&](auto view){return overlaps(unordered[i],view);}))unordered[i]=0;
                    // 保留旗標忽略對應輸入指標；先保存 COM 強參照，再解除舊的衝突。
                    for(auto pointer:targets)if(pointer)hold(pointer);for(auto pointer:unordered)if(pointer)hold(pointer);if(depth)hold(depth);
                    remove_conflicts(context,fresh,{});bind(context,"Targets",0,targets,8);bind(context,"PSUnorderedAccessViews",0,unordered,8);bind_one(context,"Depth",depth);
                    for(auto pointer:targets)if(pointer)release(pointer);for(auto pointer:unordered)if(pointer)release(pointer);if(depth)release(depth);reset_counters(context,counts);
                }else bridge.last_error="OM 輸出尺寸不符或 subresource 重疊，保留原綁定";
            }else bridge.last_error="OM 輸出槽位不合法，保留原綁定";
        }
        else if(symbol=="OMSetBlendState" || symbol=="OMGetBlendState" || symbol=="OMSetDepthStencilState" || symbol=="OMGetDepthStencilState"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);const bool blend=symbol.find("Blend")!=symbol.npos,set=symbol.find("Set")!=symbol.npos;const std::string name=blend?"Blend":"DepthState";
            if(set){bind_one(context,name,arg(1));if(blend){context->blend_factor={1,1,1,1};if(arg(2)){auto bytes=read_bytes(memory,arg(2),16);std::memcpy(context->blend_factor.data(),bytes.data(),16);}context->sample_mask=u32(3);}else context->stencil_reference=u32(2);}
            else{if(arg(1)){auto ptr=binding(context,name);if(ptr)hold(ptr);write_pointer(arg(1),ptr);}if(blend){if(arg(2))memory.write(GuestAddress{arg(2)},std::span<const std::uint8_t>{reinterpret_cast<const std::uint8_t*>(context->blend_factor.data()),16});if(arg(3))memory.store(GuestAddress{arg(3)},32,context->sample_mask);}else if(arg(2))memory.store(GuestAddress{arg(2)},32,context->stencil_reference);}
        }
        else if(symbol=="RSSetViewports" || symbol=="RSGetViewports" || symbol=="RSSetScissorRects" || symbol=="RSGetScissorRects"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);const bool set=symbol.find("Set")!=symbol.npos,viewport=symbol.find("Viewports")!=symbol.npos;const auto count=set?u32(1):static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)},32));require(count<=16);
            if(set){if(viewport){context->viewports.resize(count);for(unsigned i=0;i<count;++i){const auto data=read_bytes(memory,arg(2)+24*i,24);std::memcpy(context->viewports[i].data(),data.data(),24);require(context->viewports[i][2]>=0 && context->viewports[i][3]>=0 && context->viewports[i][4]>=0 && context->viewports[i][5]<=1);}}else{context->scissors.resize(count);for(unsigned i=0;i<count;++i){const auto data=read_bytes(memory,arg(2)+16*i,16);std::memcpy(context->scissors[i].data(),data.data(),16);}}}
            else {const auto total=viewport?context->viewports.size():context->scissors.size();memory.store(GuestAddress{arg(1)},32,total);if(arg(2))for(unsigned i=0;i<std::min<std::size_t>(count,total);++i){const auto* data=viewport?reinterpret_cast<const std::uint8_t*>(context->viewports[i].data()):reinterpret_cast<const std::uint8_t*>(context->scissors[i].data());memory.write(GuestAddress{arg(2)+i*(viewport?24:16)},std::span<const std::uint8_t>{data,viewport?24U:16U});}}
        }
        else if(symbol=="GetPrivateData" || symbol=="SetPrivateData" || symbol=="SetPrivateDataInterface"){
            graphics_handled=true;auto id=object(arg(0)).identity;const auto guid=read_guid(memory,arg(1));
            if(symbol=="GetPrivateData"){require(arg(2)!=0);const auto capacity=memory.load(GuestAddress{arg(2)},32);std::vector<std::uint8_t> value;if(id->private_interfaces.contains(guid)){const auto pointer=id->private_interfaces.at(guid);value.resize(pointer_size);std::memcpy(value.data(),&pointer,pointer_size);}else if(id->private_data.contains(guid))value=id->private_data.at(guid);else result=not_found;
                memory.store(GuestAddress{arg(2)},32,value.size());if(!result){if(capacity<value.size())result=0x887a0003U;else if(arg(3)){memory.check(GuestAddress{arg(3)},value.size(),Access::Write);if(id->private_interfaces.contains(guid))hold(id->private_interfaces.at(guid));memory.write(GuestAddress{arg(3)},value);}}}
            else {
                // 先準備新值；錯誤參數不能刪掉既有資料，同一介面覆寫也須先持有新參照。
                std::vector<std::uint8_t> value;const auto pointer=symbol=="SetPrivateDataInterface"?arg(2):0;
                if(symbol=="SetPrivateData"){require(u32(2)<=1024*1024 && (!u32(2) || arg(3)));if(u32(2))value=read_bytes(memory,arg(3),u32(2));}
                if(pointer){hold(pointer);try{id->private_interfaces.try_emplace(guid,0);}catch(...){release(pointer);throw;}}
                if(symbol=="SetPrivateData" && guid==GUID_CompositionWindowBinding && id->kind==Kind::SwapChain && id->swap_fields->composition){
                    std::uint64_t bound=0;if(!value.empty()){require(value.size()==pointer_size);std::memcpy(&bound,value.data(),pointer_size);require(gui_.windows.contains(bound));}
                    id->window=bound;id->swap_fields->present_frame.reset();id->swap_fields->present_spare.reset();
                    if(bound)id->native->drawable(native_gui_?claim_graphics_view(bound):nullptr,word(id->desc,0),word(id->desc,4));
                }
                if(!value.empty())id->private_data.insert_or_assign(guid,std::move(value));else id->private_data.erase(guid);
                const auto previous=id->private_interfaces.find(guid);const auto old=previous==id->private_interfaces.end()?0:previous->second;
                if(pointer)previous->second=pointer;else if(previous!=id->private_interfaces.end())id->private_interfaces.erase(previous);
                if(old)release(old);
            }
        }else if(symbol=="CreateBuffer" || symbol=="CreateTexture1D" || symbol=="CreateTexture3D" || (symbol=="CreateTexture2D" && memory.load(GuestAddress{arg(1)+16},32)!=103)){
            graphics_handled=true;auto device=typed(arg(0),Kind::Device);if(arg(3)){output(3);write_pointer(arg(3),0);}const bool buffer=symbol=="CreateBuffer",one=symbol=="CreateTexture1D",three=symbol=="CreateTexture3D";auto desc=read_bytes(memory,arg(1),buffer?24:one?32:three?36:44);GraphicsResourceDesc d;std::uint32_t usage=0,access=0;
            if(buffer){d.dimension=1;d.width=word(desc,0);usage=word(desc,4);d.bind=word(desc,8);access=word(desc,12);d.misc=word(desc,16);d.stride=(d.misc&0x40)?word(desc,20):0;
                // 常數緩衝：大小須為 16 的倍數。D3D11.1 在支援常數緩衝偏移時（CheckFeatureSupport 回報 ConstantBufferOffsetting）允許超過 64 KB，
                // 著色器經 *SetConstantBuffers1 的偏移一次看其中 64 KB（3DMark Sky Diver 建 16 MB 的動態常數緩衝）。
                const bool valid=d.width && d.width<=512*1024*1024 && (!(d.bind&4) || !(d.width%16));
                if(!valid && std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS"))std::fprintf(stderr,"[d3d11] CreateBuffer 拒絕 width=%u usage=%u bind=0x%x cpu=0x%x misc=0x%x stride=%u\n",d.width,usage,d.bind,access,d.misc,word(desc,20));
                require(valid);}
            else if(one){d.dimension=2;d.width=word(desc,0);d.levels=word(desc,4);d.layers=word(desc,8);d.format=word(desc,12);usage=word(desc,16);d.bind=word(desc,20);access=word(desc,24);d.misc=word(desc,28);}
            else if(three){d.dimension=4;d.width=word(desc,0);d.height=word(desc,4);d.depth=word(desc,8);d.levels=word(desc,12);d.format=word(desc,16);usage=word(desc,20);d.bind=word(desc,24);access=word(desc,28);d.misc=word(desc,32);}
            else{d.dimension=3;d.width=word(desc,0);d.height=word(desc,4);d.levels=word(desc,8);d.layers=word(desc,12);d.format=word(desc,16);d.samples=word(desc,20);d.sample_quality=word(desc,24);require(!d.sample_quality || d.sample_quality==UINT32_MAX || d.sample_quality==UINT32_MAX-1U);usage=word(desc,28);d.bind=word(desc,32);access=word(desc,36);d.misc=word(desc,40);}
            require(usage<=3 && !(access&~0x30000U) && !(usage==0 && access) && !(usage==1 && (access || !arg(2))) && !(usage==2 && (access!=0x10000 || (d.bind&0xe0))) && !(usage==3 && (d.bind || !access)));
            if(d.misc&2)require(d.dimension==3 && d.samples==1 && d.layers==1 && usage==0 && !access && !(d.misc&0x100U));
            if(!d.levels){d.levels=1;for(auto size=std::max({d.width,d.height,d.depth});size>1;size>>=1)++d.levels;put_word(desc,buffer?0:one?4:three?12:8,d.levels);}if(d.misc&2)require(d.levels==1);require(d.levels<=15 && d.layers && d.layers<=2048 && d.samples && (d.samples==1 || d.samples==2 || d.samples==4 || d.samples==8));
            if(!buffer){if(graphics_format_bc_family(d.format))require((d.dimension==3 || d.dimension==4) && !(d.width%4) && !(d.height%4) && !(d.bind&~8U) && !(d.misc&1) && d.samples==1);if(d.misc&4)require(d.dimension==3 && d.width==d.height && !(d.layers%6) && d.samples==1);require(device->native->graphics_samples_supported(d.format,d.samples));if(d.samples>1)require(!one && !three && d.levels==1 && usage==0 && !access && !arg(2) && !(d.bind&0x80));}
            if(!buffer){
                const bool combined=(d.format>=19 && d.format<=22) || (d.format>=44 && d.format<=47);
                const auto family=depth_family(d.format);
                if((d.bind&0x40) || combined || d.format==40 || d.format==55){
                    require((d.dimension==2 || d.dimension==3) && !(d.bind&0xa0) && !(d.misc&1));
                    if(d.bind&0x40)require(d.format==family[0] || d.format==family[1]);
                    if(d.format==family[1])require(!(d.bind&8));
                }
            }
            if(!arg(3))result=1;
            else{
                const bool direct=d3d11_direct_upload_enabled();
                if(buffer && arg(2) && direct)d.initialized=d.width;
                auto native=device->native->graphics_resource(d);++bridge.resource_creations[std::string(symbol)];if(!buffer && graphics_local())++bridge.worker_texture_creations;
                auto id=create(buffer?Kind::BufferObject:one?Kind::Texture1D:three?Kind::Texture3D:Kind::Texture,device->root);
                id->resource=std::move(native);id->desc=std::move(desc);id->pristine=pristine_staging_enabled && usage==3 && !arg(2);
                if(buffer && !usage && !id->api10 && d.bind==4 && !d.misc && d.width<=D3D11RepeatedUpdate::limit && D3D11RepeatedUpdate::enabled())id->repeated_update.track(d.width);
                if(!buffer && !one && !three)for(unsigned i=0;i<11;++i)id->texture_desc[i]=word(id->desc,4*i);
                try{
                if(buffer && guest_queries && !id->api10)publish_resource_query(memory,*id,*device);
                if(arg(2))for(unsigned i=0;i<d.levels*d.layers;++i){
                    const auto at=arg(2)+i*(x86_?12:16);
                    const auto data=memory.load(GuestAddress{at},pointer_bits);
                    const auto row=static_cast<std::uint32_t>(memory.load(GuestAddress{at+pointer_size},32));
                    const auto depth=static_cast<std::uint32_t>(memory.load(GuestAddress{at+pointer_size+4},32));
                    const auto level=i%d.levels,w=std::max(1U,d.width>>level),h=std::max(1U,d.height>>level),z=std::max(1U,d.depth>>level);
                    const auto pitch=buffer?std::array{d.width,1U}:graphics_format_pitch(d.format,w,h);
                    require(buffer || one || row>=pitch[0]);
                    const auto size=buffer?d.width:std::uint64_t{depth}*(z-1)+std::uint64_t{row}*(pitch[1]-1)+pitch[0];
                    require(size<=512*1024*1024);
                    const auto view=subresource(id,i);
                    const auto line=one?pitch[0]:row,plane=three?depth:0U;
                    std::vector<std::uint8_t> storage;
                    std::span<const std::uint8_t> bytes;
                    if(direct && !memory.working_set_watch_enabled()){
                        bytes=memory.readable_prefix(GuestAddress{data},size);
                        if(bytes.size()!=size && !three &&
                           try_graphics_split_initial_upload(*device->native,view,memory,GuestAddress{data},size,line))continue;
                    }
                    if(bytes.size()!=size){
                        storage=read_bytes(memory,data,size);
                        bytes=storage;
                    }
                    if(!direct || !try_graphics_initial_upload(*device->native,view,bytes,line,plane))
                        device->native->graphics_write(view,bytes,line,plane);
                }}
                catch(...){release(id->root);throw;}write_pointer(arg(3),id->root);}
        }else if(symbol=="OpenSharedResource"){
            graphics_handled=true;auto device=typed(arg(0),Kind::Device);output(3);write_pointer(arg(3),0);const auto guid=read_guid(memory,arg(2));
            // 與對開啟後的材質查詢介面相同：Direct3D 介面回傳材質本身，DXGI 資源／表面介面回傳同一身分的對應指標。
            const bool resource_interface=guid==IID_IDXGIResource || guid==IID_IDXGIDeviceSubObject || guid==IID_IDXGIObject,surface_interface=guid==IID_IDXGISurface;
            if(guid!=IID_ID3D11Texture2D && guid!=IID_ID3D11Texture2D1 && guid!=IID_ID3D11Resource && guid!=IID_ID3D11DeviceChild && guid!=IID_IUnknown && !resource_interface && !surface_interface){
                if(std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS")){std::fprintf(stderr,"[d3d11] OpenSharedResource 不支援的介面 ");for(const auto byte:guid)std::fprintf(stderr,"%02x",byte);std::fprintf(stderr,"\n");}
                result=no_interface;
            }
            else{const auto found=bridge.shared_resource(arg(1));auto resource=found?found->resource.lock():std::shared_ptr<GraphicsResource>{};
                if(!resource)result=0x887a0001U;
                else{if(auto producer=found->producer.lock())producer->graphics_flush(true);auto id=create(Kind::Texture,device->root);id->resource=std::move(resource);id->desc=found->desc;for(unsigned i=0;i<11;++i)id->texture_desc[i]=word(id->desc,4*i);
                    write_pointer(arg(3),resource_interface?interface(id,Kind::DxgiResource):surface_interface?interface(id,Kind::DxgiSurface):id->root);}}
        }else if(symbol=="BufferGetDesc" || symbol=="Texture1DGetDesc" || symbol=="Texture3DGetDesc" || symbol=="GraphicsGetDesc"){
            graphics_handled=true;auto id=object(arg(0)).identity;memory.write(GuestAddress{arg(1)},id->desc);
        }else if(symbol=="ResourceGetType" && object(arg(0)).identity->resource){graphics_handled=true;memory.store(GuestAddress{arg(1)},32,object(arg(0)).identity->resource->desc.dimension);}
        else if(symbol=="SetEvictionPriority" || symbol=="GetEvictionPriority"){
            graphics_handled=true;auto id=object(arg(0)).identity;if(symbol=="SetEvictionPriority")id->priority=u32(1);else result=id->priority;
        }else if(symbol=="CreateShaderResourceView" || symbol=="CreateRenderTargetView" || symbol=="CreateDepthStencilView" || symbol=="CreateUnorderedAccessView"){
            graphics_handled=true;auto device=typed(arg(0),Kind::Device),resource=object(arg(1)).identity;require(resource->device==device->root && bool(resource->resource));if(arg(3)){output(3);write_pointer(arg(3),0);}const bool srv=symbol=="CreateShaderResourceView",rtv=symbol=="CreateRenderTargetView",dsv=symbol=="CreateDepthStencilView";require(resource->resource->desc.bind&(srv?8U:rtv?0x20U:dsv?0x40U:0x80U));const auto& d=resource->resource->desc;GraphicsView v{resource->resource,d.format,0,d.levels,0,d.layers};std::vector<std::uint8_t> desc(srv || dsv?24:20);
            if(arg(2))desc=read_bytes(memory,arg(2),desc.size());else{put_word(desc,0,d.format);put_word(desc,4,(d.dimension==1?1:d.dimension==2?(d.layers>1?3:2):d.dimension==4?8:d.samples>1?(d.layers>1?7:6):(d.layers>1?5:4))-(dsv?1U:0U));if(srv && d.samples==1)put_word(desc,12,d.levels);if(d.layers>1){const auto at=d.samples>1?(dsv?16U:12U):srv || dsv?20U:16U;put_word(desc,at,d.layers);}}
            if(!arg(2) && srv && (d.misc&4)){put_word(desc,4,d.layers>6?10U:9U);if(d.layers>6)put_word(desc,20,d.layers/6);}
            static const bool trace_views=[] {const auto* value=std::getenv("X64ARM_TRACE_D3D11_VIEWS");return value && std::string_view(value)=="1";}();
            if(trace_views)std::fprintf(stderr,"d3d11_view op=%.*s resource_format=%u resource_dim=%u size=%ux%ux%u layers=%u levels=%u samples=%u bind=0x%x explicit=%u view=%u,%u,%u,%u,%u,%u\n",
                static_cast<int>(symbol.size()),symbol.data(),d.format,d.dimension,d.width,d.height,d.depth,d.layers,d.levels,d.samples,d.bind,arg(2)?1U:0U,
                word(desc,0),word(desc,4),word(desc,8),word(desc,12),word(desc,16),desc.size()>20?word(desc,20):0U);
            v.format=word(desc,0)?word(desc,0):d.format;put_word(desc,0,v.format);const auto dimension=word(desc,4)+(dsv?1U:0U),base=dsv?12U:8U;v.dimension=dimension;if(const auto family=graphics_format_bc_family(d.format))require(srv && v.format!=family && graphics_format_bc_family(v.format)==family && (d.format==family || d.format==v.format));
            if(dsv){v.flags=word(desc,8);require(!(v.flags&~3U));}
            if(d.dimension==1){
                require(dimension==1 || (srv && dimension==11));
                if(srv && dimension==11){v.flags=word(desc,16);require(!(v.flags&~1U) && (!(v.flags&1) || (v.format==39 && (d.misc&0x20) && !d.stride)));}
                const auto stride=d.stride?d.stride:graphics_format_bytes(v.format);require(stride);
                const auto first=std::uint64_t{word(desc,8)}*stride,count=std::uint64_t{word(desc,12)}*stride;
                if(arg(2)){require(count && first<=d.width && count<=d.width-first);v.first=static_cast<std::uint32_t>(first);v.count=static_cast<std::uint32_t>(count);}
                else{v.first=0;v.count=(d.width/stride)*stride;require(v.count);put_word(desc,8,0);put_word(desc,12,d.width/stride);}
                v.level=0;v.levels=1;
            }
            else{
                const bool array=dimension==3 || dimension==5 || dimension==7,msaa=dimension==6 || dimension==7;
                // 單一樣本、單一 mip 的貼圖可用多重取樣維度建立 RTV／DSV（多重取樣資源本來就只有一層 mip，語義與第 0 層的 2D view 相同；
                // DXVK 同樣接受）。《女神異聞錄 4 黃金版》開啟 MSAA 設定時對單一樣本的深度貼圖建立 TEXTURE2DMS 的 DSV。描述元欄位仍依
                // 多重取樣版面讀取，後端改用一般 2D view；有多層 mip 的貼圖與 SRV（著色器端型別不同）仍拒絕。
                const bool single_sample_msaa=msaa && d.dimension==3 && d.samples<=1 && d.levels==1 && (rtv || dsv);
                require(d.dimension==2?(dimension==2 || dimension==3):d.dimension==3?(d.samples>1?msaa:(single_sample_msaa || dimension==4 || dimension==5 || (srv && (dimension==9 || dimension==10)))):dimension==8);
                if(single_sample_msaa)v.dimension=dimension==6?4U:5U;
                v.level=msaa?0:word(desc,base);v.levels=srv && !msaa?word(desc,12):1;
                require(v.level<d.levels);
                if(v.levels==UINT32_MAX){v.levels=d.levels-v.level;put_word(desc,12,v.levels);}if(!v.levels)v.levels=1;
                require(v.levels<=d.levels-v.level);
                if(dimension==9 || dimension==10){require(srv && (d.misc&4) && d.dimension==3);v.slice=dimension==10?word(desc,16):0;auto cubes=dimension==10?word(desc,20):1U;
                    // NumCubes 為 UINT_MAX 表示從 First2DArrayFace 起的全部 Cube；GetDesc 回報實際數量。
                    if(cubes==UINT32_MAX && v.slice<d.layers){cubes=(d.layers-v.slice)/6;put_word(desc,20,cubes);}
                    require(cubes && cubes<=d.layers/6 && !(v.slice%6));v.slices=cubes*6;}
                else if(array){const auto at=msaa?base:srv?16U:base+4;v.slice=word(desc,at);v.slices=word(desc,at+4);if(v.slices==UINT32_MAX && v.slice<d.layers){v.slices=d.layers-v.slice;put_word(desc,at+4,v.slices);}}
                // 非陣列 view 只選取第一層；底層資源仍可有多層，不得擴成整個陣列。
                else v.slices=1;
                const auto layer_limit=d.dimension==4 && rtv?std::max(1U,d.depth>>v.level):d.layers;
                if(d.dimension==4 && rtv){require(dimension==8);v.slice=arg(2)?word(desc,12):0;v.slices=arg(2)?word(desc,16):layer_limit;if(v.slices==UINT32_MAX && v.slice<layer_limit)v.slices=layer_limit-v.slice;if(!arg(2)){put_word(desc,12,v.slice);put_word(desc,16,v.slices);}}
                require(v.slice<layer_limit && v.slices && v.slices<=layer_limit-v.slice);
                const bool depth_resource=(d.bind&0x40) || (d.format>=19 && d.format<=22) || (d.format>=44 && d.format<=47) || d.format==40 || d.format==55;
                if(depth_resource || dsv){
                    const auto family=depth_family(d.format);require(family[0] && !rtv && (srv || dsv));
                    require(d.dimension==2 || d.dimension==3);
                    if(dsv)require(v.format==family[1] && (d.format==family[0] || d.format==family[1]) && (!(v.flags&2) || family[3]));
                    else require((v.format==family[2] || (family[3] && v.format==family[3])) && (d.format==family[0] || d.format==v.format));
                }
            }
            if(!srv && !rtv && !dsv && d.dimension==1){
                v.flags=word(desc,16);require(!(v.flags&~7U) && (v.flags&6)!=6 && (!(v.flags&1) || (v.flags==1 && v.format==39 && (d.misc&0x20))) && (!(v.flags&6) || (!v.format && d.stride && (d.misc&0x40))));
                if((v.flags&6) && arg(3)){GraphicsResourceDesc counter;counter.width=4;v.counter=device->native->graphics_resource(counter);++bridge.resource_creations["UavCounter"];}
            }
            if(!arg(3))result=1;else {
                auto id=create(srv?Kind::ShaderResource:rtv?Kind::RenderTarget:dsv?Kind::DepthView:Kind::Unordered,device->root);
                try{
                    id->internal_texture=!id->api10;
                    if(id->internal_texture)retain(arg(1));else hold(arg(1));
                    id->texture=arg(1);id->graphics_view=v;id->desc=std::move(desc);
                    if(guest_queries && !id->api10)publish_resource_query(memory,*id,*device);
                    write_pointer(arg(3),id->root);
                }catch(...){release(id->root);throw;}
            }
        }else if(symbol=="GetResource" && graphics_view_kind(object(arg(0)).kind)){graphics_handled=true;auto id=object(arg(0)).identity;hold(id->texture);write_pointer(arg(1),id->texture);}
        else if(symbol=="CreateGeometryShaderWithStreamOutput"){
            graphics_handled=true;const bool ten=service.family=="internal-d3d10";const unsigned out=ten?6:9;auto device=typed(arg(0),Kind::Device);
            if(arg(out)){output(out);write_pointer(arg(out),0);}require(arg(2)>0 && arg(2)<=16*1024*1024 && u32(4)<=64);
            if(!ten && arg(8))require(typed(arg(8),Kind::ClassLinkage)->device==device->root);
            const auto bytes=read_bytes(memory,arg(1),static_cast<std::size_t>(arg(2)));auto reflected=std::make_shared<dxbc::Reflection>(bytes);
            const auto stage=!reflected->version?6U:(reflected->version>>16)==1?0U:2U;auto shader=device->native->graphics_shader_private(stage,bytes);
            for(unsigned i=0;i<u32(4);++i){
                const auto at=arg(3)+i*(ten?(x86_?12:16):(x86_?16:24));const auto name_offset=ten?0U:x86_?4U:8U;
                GraphicsStreamElement e;e.stream=ten?0:static_cast<unsigned>(memory.load(GuestAddress{at},32));
                const auto name=memory.load(GuestAddress{at+name_offset},pointer_bits);if(name)e.semantic=read_ansi(memory,name);
                const auto fields=at+name_offset+pointer_size;e.index=static_cast<unsigned>(memory.load(GuestAddress{fields},32));
                e.first=static_cast<unsigned>(memory.load(GuestAddress{fields+4},8));e.count=static_cast<unsigned>(memory.load(GuestAddress{fields+5},8));e.slot=static_cast<unsigned>(memory.load(GuestAddress{fields+6},8));shader->stream_output.push_back(std::move(e));
            }
            if(ten){if(std::all_of(shader->stream_output.begin(),shader->stream_output.end(),[](const auto& e){return !e.slot;}))shader->stream_strides[0]=u32(5);}
            else {require(u32(6)<=4);for(unsigned i=0;i<u32(6);++i)shader->stream_strides[i]=static_cast<unsigned>(memory.load(GuestAddress{arg(5)+4*i},32));shader->rasterized_stream=u32(7);}
            stream_output::validate(*shader,*reflected);
            if(!arg(out))result=1;else {auto id=create(Kind::GeometryShader,device->root);id->shader=std::move(shader);if(reflected)id->reflection_fields->reflection=std::move(reflected);id->desc=bytes;write_pointer(arg(out),id->root);}
        }
        else if(symbol=="CreateVertexShader" || symbol=="CreatePixelShader" || symbol=="CreateComputeShader" || symbol=="CreateGeometryShader" || symbol=="CreateHullShader" || symbol=="CreateDomainShader"){
            graphics_handled=true;auto device=typed(arg(0),Kind::Device);if(arg(4)){output(4);write_pointer(arg(4),0);}require(arg(2)>0 && arg(2)<=16*1024*1024);if(arg(3))require(typed(arg(3),Kind::ClassLinkage)->device==device->root);const auto stage=symbol=="CreateVertexShader"?0U:symbol=="CreatePixelShader"?1U:symbol=="CreateComputeShader"?5U:symbol=="CreateGeometryShader"?2U:symbol=="CreateHullShader"?3U:4U;
            {const auto bytes=read_bytes(memory,arg(1),static_cast<std::size_t>(arg(2)));
                // 所有建立路徑仍需完整驗證。一般著色器只在綁定及繪製時需要類別連結資料，
                // 驗證後即釋放其他描述，避免和編譯器、快取一起佔用記憶體。
                std::shared_ptr<dxbc::Reflection> reflected;
                {
                    dxbc::Reflection info(bytes);
                    require(!info.interface_slots || arg(3));
                    if(device->api10 || arg(3) || info.linkage)
                        reflected=std::make_shared<dxbc::Reflection>(std::move(info));
                }
                // 背景編譯：著色器尚未就緒時讓呼叫者等待（ShaderRetry），其他執行緒與協調者照常執行，完成後重新執行整個建立呼叫
                //（命中快取）。只在常駐 AOT 多 vCPU 的完整服務路徑；worker 與協調者本地路徑不可等待（資格檢查已把未就緒者交回這裡）。
                if(resident_execution_depth_>0 && runtime_.processor_count>1 && threads_.items.size()>1 && !graphics_local() && !graphics_coordinator_local() &&
                   threads_.current!=present_thread_){
                    static const bool notify_ready=[] {
                        const auto* value=std::getenv("X64ARM_SHADER_READY_WAKE");
                        return !value || std::string_view(value)!="0";
                    }();
                    if(const auto ticket=device->native->graphics_shader_prefetch(stage,bytes,notify_ready?mapping_wake():nullptr)){
                        auto& waiter=threads_.items.at(threads_.current);waiter.status=ThreadStatus::Waiting;waiter.wait={};waiter.wait.kind=ThreadWaitKind::ShaderRetry;
                        waiter.wait.deadline=runtime_.clock_ticks+UINT64_C(300000000); // 30 秒保底，到期仍未完成就再等一輪
                        shader_waits_[threads_.current]={device->native,ticket};record_diagnostic("d3d11_shader_wait");
                        static const bool trace_waits=std::getenv("X64ARM_TRACE_SHADER_WAITS")!=nullptr;
                        if(trace_waits)std::fprintf(stderr,"shader_wait_begin pid=%llu thread=%llu ticket=0x%llx stage=%u unix_us=%llu\n",
                            static_cast<unsigned long long>(process_id()),static_cast<unsigned long long>(threads_.current),
                            static_cast<unsigned long long>(ticket),stage,static_cast<unsigned long long>(
                                std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count()));
                        static const bool trace_async=std::getenv("X64ARM_TRACE_SHADER_ASYNC")!=nullptr;
                        if(trace_async)std::fprintf(stderr,"[shader_async] wait thread=%llu stage=%u ticket=%llx\n",static_cast<unsigned long long>(threads_.current),stage,static_cast<unsigned long long>(ticket));
                        schedule(state,memory);return std::nullopt;
                    }
                }
                auto shader=device->native->graphics_shader(stage,bytes);if(!arg(4))result=1;else {auto id=create(stage==0?Kind::VertexShader:stage==1?Kind::PixelShader:stage==2?Kind::GeometryShader:stage==3?Kind::HullShader:stage==4?Kind::DomainShader:Kind::ComputeShader,device->root);id->shader=std::move(shader);if(reflected)id->reflection_fields->reflection=std::move(reflected);if(arg(3)){bind_one(id,"ClassLinkage",arg(3));typed(arg(3),Kind::ClassLinkage)->effect_fields->class_linkage->shaders.push_back(id->reflection_fields->reflection);}write_pointer(arg(4),id->root);}}
        }else if(symbol=="CreateInputLayout"){
            graphics_handled=true;auto device=typed(arg(0),Kind::Device);if(arg(5)){output(5);write_pointer(arg(5),0);}require(u32(2)<=32 && arg(4)<=16*1024*1024);const dxbc::Reflection signature(read_bytes(memory,arg(3),static_cast<std::size_t>(arg(4))));std::vector<GraphicsElement> elements;std::array<std::uint32_t,32> ends{};
            // D3D11 規定：逐頂點元素的 InstanceDataStepRate 必須為 0；逐實例元素為 0 合法，代表所有實例共用同一筆資料（不前進）。
            // 診斷：X64ARM_TRACE_GRAPHICS_ERRORS 時列出每個元素的語意與格式，以及著色器簽章要的輸入，核對失敗原因。
            if(std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS")){std::string text;for(unsigned i=0;i<u32(2);++i){const auto at=arg(1)+i*(x86_?28:32);const auto fields=bytes32(at+pointer_size,6);text+=read_ansi(memory,memory.load(GuestAddress{at},pointer_bits))+std::to_string(fields[0])+":f"+std::to_string(fields[1])+(device->native->graphics_vertex_format_supported(fields[1])?"":"!")+":s"+std::to_string(fields[2])+":o"+std::to_string(fields[3])+":c"+std::to_string(fields[4])+" ";}text+="| 簽章 ";for(const auto& input:signature.signatures[0])text+=input.name+std::to_string(input.index)+":sys"+std::to_string(input.system)+" ";std::fprintf(stderr,"[d3d11_input_layout] %s\n",text.c_str());}
            for(unsigned i=0;i<u32(2);++i){const auto at=arg(1)+i*(x86_?28:32);GraphicsElement e;e.semantic=read_ansi(memory,memory.load(GuestAddress{at},pointer_bits));const auto fields=bytes32(at+pointer_size,6);e.index=fields[0];e.format=fields[1];e.slot=fields[2];e.offset=fields[3];e.classification=fields[4];e.step=fields[5];require(e.slot<32 && e.classification<2 && (e.classification || !e.step) && device->native->graphics_vertex_format_supported(e.format));if(e.offset==UINT32_MAX)e.offset=ends[e.slot];ends[e.slot]=e.offset+graphics_format_bytes(e.format);elements.push_back(e);}
            for(const auto& input:signature.signatures[0])if(input.system!=6 && input.system!=8)require(std::any_of(elements.begin(),elements.end(),[&](const auto& e){return e.index==input.index && e.semantic.size()==input.name.size() && std::equal(e.semantic.begin(),e.semantic.end(),input.name.begin(),[](char x,char y){return std::toupper(static_cast<unsigned char>(x))==std::toupper(static_cast<unsigned char>(y));});}));if(!arg(5))result=1;else {auto id=create(Kind::Layout,device->root);id->layout=std::move(elements);write_pointer(arg(5),id->root);}
        }else if(symbol=="CreateBlendState" || symbol=="CreateDepthStencilState" || symbol=="CreateRasterizerState" || symbol=="CreateSamplerState"){
            graphics_handled=true;auto device=typed(arg(0),Kind::Device);if(arg(2)){output(2);write_pointer(arg(2),0);}const bool blend=symbol=="CreateBlendState",depth=symbol=="CreateDepthStencilState",sampler=symbol=="CreateSamplerState";auto desc=read_bytes(memory,arg(1),blend?264:depth?52:sampler?52:40);std::shared_ptr<GraphicsSampler> native;if(sampler)native=device->native->graphics_sampler(desc);if(!arg(2))result=1;else{auto id=create(blend?Kind::Blend:depth?Kind::DepthState:sampler?Kind::Sampler:Kind::Raster,device->root);id->desc=std::move(desc);id->sampler=std::move(native);write_pointer(arg(2),id->root);}
        }else if(symbol=="SetPredication" || symbol=="GetPredication"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);
            if(symbol=="SetPredication"){
                if(arg(1)){const auto query=typed(arg(1),Kind::Predicate);require(query->device==context->device && !query->query_fields->query_active && (context->context_type || query->query_fields->query_ready));}
                bind_one(context,"Predicate",arg(1));context->predicate_value=u32(2)!=0;
            }else{
                if(arg(1)){const auto pointer=binding(context,"Predicate");if(pointer)hold(pointer);write_pointer(arg(1),pointer);}
                if(arg(2))memory.store(GuestAddress{arg(2)},32,context->predicate_value);
            }
        }else if(symbol=="IASetVertexBuffers" || symbol=="IAGetVertexBuffers"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);require(u32(1)<=32 && u32(2)<=32-u32(1));if(symbol=="IASetVertexBuffers"){std::vector<std::uint64_t> values(u32(2));for(unsigned i=0;i<u32(2);++i){values[i]=arg(3)?memory.load(GuestAddress{arg(3)+i*pointer_size},pointer_bits):0;if(values[i] && outputs_conflict(context,values[i]))values[i]=0;context->pipeline->strides[u32(1)+i]=arg(4)?static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)+4*i},32)):0;context->pipeline->offsets[u32(1)+i]=arg(5)?static_cast<std::uint32_t>(memory.load(GuestAddress{arg(5)+4*i},32)):0;}bind(context,"Vertices",u32(1),values,32);}
            else for(unsigned i=0;i<u32(2);++i){if(arg(3)){const auto ptr=binding(context,"Vertices",u32(1)+i);if(ptr)hold(ptr);write_pointer(arg(3)+i*pointer_size,ptr);}if(arg(4))memory.store(GuestAddress{arg(4)+4*i},32,context->pipeline->strides[u32(1)+i]);if(arg(5))memory.store(GuestAddress{arg(5)+4*i},32,context->pipeline->offsets[u32(1)+i]);}
        }else if(symbol=="IASetIndexBuffer" || symbol=="IAGetIndexBuffer"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);if(symbol=="IASetIndexBuffer"){require(d3d11_index_format_allowed(arg(1),u32(2)));if(arg(1)){const auto buffer=typed(arg(1),Kind::BufferObject);require(d3d11_index_buffer_bindable(*context,*buffer));}bind_one(context,"Index",arg(1));context->index_format=u32(2);context->index_offset=u32(3);}else{if(arg(1)){auto ptr=binding(context,"Index");if(ptr)hold(ptr);write_pointer(arg(1),ptr);}if(arg(2))memory.store(GuestAddress{arg(2)},32,context->index_format);if(arg(3))memory.store(GuestAddress{arg(3)},32,context->index_offset);}
        }else if(symbol=="IASetPrimitiveTopology" || symbol=="IAGetPrimitiveTopology"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);
            // 列舉以外的值照樣記下，之後的繪製不產生圖元（見 MetalGl::graphics_draw）。
            if(symbol=="IASetPrimitiveTopology")context->topology=u32(1);
            else memory.store(GuestAddress{arg(1)},32,context->topology);
        }else if(symbol=="SOSetTargets" || symbol=="SOGetTargets"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);const auto count=u32(1);require(count<=4);
            if(symbol=="SOSetTargets"){
                std::array<std::uint64_t,4> values{};std::array<std::uint32_t,4> offsets{};
                for(unsigned i=0;i<count;++i){values[i]=arg(2)?memory.load(GuestAddress{arg(2)+i*pointer_size},pointer_bits):0;offsets[i]=arg(3)?static_cast<std::uint32_t>(memory.load(GuestAddress{arg(3)+4*i},32)):0;
                    if(values[i]){const auto buffer=typed(values[i],Kind::BufferObject);require(buffer->device==context->device && (buffer->resource->desc.bind&0x10) && (offsets[i]==UINT32_MAX || (!(offsets[i]&3) && offsets[i]<=buffer->resource->desc.width)));}
                }
                require(nonconflicting(values));for(auto pointer:values)if(pointer)hold(pointer);remove_conflicts(context,values,"StreamOutput");
                bind(context,"StreamOutput",0,values,4);for(auto pointer:values)if(pointer)release(pointer);context->pipeline->stream_offsets=offsets;
                // 重設與 SO 繪製共用後台佇列；不能在呼叫端覆寫仍被前一筆繪製使用的游標。
                for(unsigned i=0;i<count;++i)if(values[i] && offsets[i]!=UINT32_MAX){auto resource=object(values[i]).identity->resource;const auto offset=offsets[i];submit(context,{[resource,offset](auto& native){native.graphics_post([resource,offset](auto&){resource->stream_cursor=offset;resource->stream_vertices=0;});}},false);}
            }else if(arg(2))for(unsigned i=0;i<count;++i){const auto pointer=binding(context,"StreamOutput",i);if(pointer)hold(pointer);write_pointer(arg(2)+i*pointer_size,pointer);}
        }else if(symbol=="Draw" || symbol=="DrawIndexed" || symbol=="DrawInstanced" || symbol=="DrawIndexedInstanced"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);
            // 延遲內容：從快照池取一份快取物件，就地更新後直接交給命令清單（見 D3D11DeferredDrawPool）。
            std::unique_ptr<D3D11DrawCache> lease;
            if(context->context_type && d3d11_deferred_draw_pool_enabled()){if(!context->context_fields->deferred_draw_pool)context->context_fields->deferred_draw_pool=std::make_shared<D3D11DeferredDrawPool>();lease=context->context_fields->deferred_draw_pool->acquire();}
            auto& draw=lease?d3d11_draw_state(bridge,context,d3d11_shared_stages(*context)?D3D11DrawScope::Graphics:D3D11DrawScope::All,symbol,lease.get()):draw_state(context);draw.count=u32(1);draw.indexed=symbol.find("Indexed")!=symbol.npos;const bool instanced=symbol.find("Instanced")!=symbol.npos;draw.instances=instanced?u32(2):1;draw.start=u32(instanced?3:2);if(draw.indexed)draw.base_vertex=static_cast<std::int32_t>(u32(instanced?4:3));if(instanced)draw.start_instance=u32(draw.indexed?5:4);assign_visibility(context,draw);
            // 立即模式且未設 predicate 時直接執行：submit 對立即 context 本來就同步呼叫，包成 std::function 只多一次
            // 63 KB 狀態的搬移與堆積配置（微基準每次約 3.9 µs）。延遲 context 與 predicate 仍走 submit。
            if(direct_submit(context)){context->native->graphics_draw_retained(draw);count_direct(context,1,0);}
            else if(lease)submit(context,recorded_draw_pooled(context->context_fields->deferred_draw_pool,std::move(lease)));
            else submit(context,recorded_draw(draw));
        }else if(symbol=="DrawIndexedInstancedIndirect" || symbol=="DrawInstancedIndirect" || symbol=="DispatchIndirect"){
            // 參數 buffer 須以 D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS 建立，offset 4 位元組對齊且整組參數在範圍內；
            // 不合法時與 runtime 相同略過呼叫（void 方法，debug layer 才報錯）。參數交給後端的原生間接呼叫，不讀回 CPU。
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);auto arguments=typed(arg(1),Kind::BufferObject);const auto offset=u32(2);
            const bool dispatch=symbol=="DispatchIndirect",indexed=symbol=="DrawIndexedInstancedIndirect";const auto size=dispatch?12U:indexed?20U:16U;
            const auto& desc=arguments->resource->desc;
            if(arguments->device!=context->device || !(desc.misc&0x10U) || (offset&3U) || std::uint64_t{offset}+size>desc.width)bridge.last_error=std::string(symbol)+" 的參數 buffer、旗標或 offset 不合法";
            else if(dispatch){
                const auto& stages=d3d11_draw_state(bridge,context,D3D11DrawScope::Compute,symbol).stages;auto resource=arguments->resource;
                if(direct_submit(context)){context->native->graphics_dispatch_indirect(stages[5],resource,offset);count_direct(context,0,1);}
                else submit(context,recorded_dispatch_indirect(stages,resource,offset));
            }else{
                auto& draw=draw_state(context);draw.indexed=indexed;draw.indirect=arguments->resource;draw.indirect_offset=offset;
                assign_visibility(context,draw);
                if(direct_submit(context)){context->native->graphics_draw_retained(draw);count_direct(context,1,0);}
                else submit(context,recorded_draw(draw));
            }
        }else if(symbol=="DrawAuto"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);const auto& draw=draw_state(context);require(bool(draw.vertices[0].resource));
            submit(context,recorded_draw_auto(draw));
        }else if(symbol=="Dispatch"){
            // 只建運算階段（與立即內容的前端路徑相同）；錄製的命令共用同一份階段狀態，不複製。
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);
            const auto& stages=d3d11_draw_state(bridge,context,D3D11DrawScope::Compute,symbol).stages;const std::array groups{u32(1),u32(2),u32(3)};
            if(direct_submit(context)){context->native->graphics_dispatch_retained(stages[5],groups);count_direct(context,0,1);}
            else submit(context,recorded_dispatch(stages,groups));
        }else if(symbol=="ClearRenderTargetView" || symbol=="ClearDepthStencilView"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);auto view=view_of(arg(1));std::array<float,4> values{};const bool depth=symbol=="ClearDepthStencilView";if(depth){const auto bits=x86_?u32(3):(std::uint32_t{state.xmm[3][0]}|(std::uint32_t{state.xmm[3][1]}<<8)|(std::uint32_t{state.xmm[3][2]}<<16)|(std::uint32_t{state.xmm[3][3]}<<24));values[0]=std::bit_cast<float>(bits);values[1]=static_cast<float>(u32(4));}else {auto bytes=read_bytes(memory,arg(2),16);std::memcpy(values.data(),bytes.data(),16);}
            const auto flags=depth?u32(2):0U;if(depth)require(flags && !(flags&~3U));
            const auto tracked_flags=flags|clear_tracking(context,view);
            submit(context,{[view,values,flags=tracked_flags](auto& native){native.graphics_clear(view,values,flags);}});
        }else if(symbol=="CopyStructureCount"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context),destination=typed(arg(1),Kind::BufferObject),source=typed(arg(3),Kind::Unordered);const auto offset=u32(2);auto counter=source->graphics_view.counter;
            if(counter && destination->device==context->device && source->device==context->device && !(offset&3) && std::uint64_t{offset}+4<=destination->resource->desc.width){
                // 目的可以是 STAGING 緩衝（讀回計數的常見寫法）：與 Copy* 相同，保留的 Map 區塊失效並更新完成旗標。
                StagingFence staging_fence;staging_fence.arm(context,destination,nullptr);drop_persistent(destination);destination->pristine=false;destination->repeated_update.forget();
                const GraphicsView dst{destination->resource},src{counter};submit(context,{[dst,src,offset](auto& native){native.graphics_copy(dst,src,{offset,0,0},{0,0,0,4,1,1});}});
            }
            else bridge.last_error="CopyStructureCount 的來源或目的範圍不合法";
        }else if(symbol=="ClearUnorderedAccessViewUint" || symbol=="ClearUnorderedAccessViewFloat"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context),view=typed(arg(1),Kind::Unordered);require(view->device==context->device);const auto raw=bytes32(arg(2),4);std::array<std::uint32_t,4> values{};std::copy(raw.begin(),raw.end(),values.begin());
            const auto target=view->graphics_view;const bool floating=symbol.ends_with("Float");// 文件：Float 版只用於 FLOAT／UNORM／SNORM UAV，其他 UAV 的呼叫「不送達驅動」即略過；Uint 版適用任何 UAV。
            submit(context,{[target,values,floating](auto& native){if(!native.graphics_clear_unordered(target,values,floating) && !floating)throw std::invalid_argument("UAV 清除值與格式不相容");}});
        }else if(symbol=="ClearState" || symbol=="D3DX10UnsetAllDeviceObjects"){
            // D3DX10UnsetAllDeviceObjects(ID3D10Device*)：解除裝置上所有繫結，與 D3D10 裝置的 ClearState 相同（作用於其內部 context）。
            graphics_handled=true;auto context=symbol=="ClearState"?typed(arg(0),Kind::Context):typed(typed(arg(0),Kind::Device)->immediate_context,Kind::Context);
            clear_bindings(context);context->pipeline->linkage_constants={};context->pipeline->linkage_keys={};}
        // 明確的 Flush 一律實際提交（序號 0）：後端在提交時回收已完成批次、釋出延後銷毀資源的 GPU 額度。回收在命令執行緒上進行，Flush 返回時不一定已完成；
        // Flush 文件的 ClearState＋Flush 後立即配置若額度不足，由代理的 graphics_resource 同步、提交後重試。仍記錄序號，讓之後的 GetData 知道 End 已被涵蓋。
        // 延遲內容的 Flush 沒有作用（命令要到 ExecuteCommandList 才送出），不是錯誤；3DMark Fire Strike 在 deinit 時會呼叫。
        else if(symbol=="Flush"){graphics_handled=true;auto context=typed(arg(0),Kind::Context);if(!context->context_type)flush_explicit(context);}
        else if(symbol=="SetResourceMinLOD"){
            // 只對以 D3D11_RESOURCE_MISC_RESOURCE_CLAMP 建立的貼圖有效；其他資源的設定由執行階段忽略。
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);const auto id=object(arg(1)).identity;
            require(id->resource && id->device==context->device);
            float value=0;if(x86_)value=std::bit_cast<float>(u32(2));else std::memcpy(&value,state.xmm[2].data(),4);
            if((id->resource->desc.misc&0x80U) && id->resource->desc.dimension!=1){
                value=std::isnan(value)?0.0F:std::clamp(value,0.0F,static_cast<float>(id->resource->desc.levels-1));
                id->min_lod=value;submit(context,{[resource=id->resource,value](auto& native){native.graphics_resource_min_lod(resource,value);}});
            }
        }
        else if(symbol=="GetResourceMinLOD"){
            graphics_handled=true;(void)typed(arg(0),Kind::Context);const auto id=object(arg(1)).identity;require(bool(id->resource));float_result=id->min_lod;
        }
        else if(symbol=="WriteToSubresource" || symbol=="ReadFromSubresource"){
            // 只能用於以 Map(…, NULL) 對應的預設用途貼圖。D3D11_FEATURE_D3D11_OPTIONS2 照實回報 MapOnDefaultTextures=FALSE，
            // 這種對應不會成立；資源未對應時執行階段略過呼叫，不改變任何內容。
            graphics_handled=true;(void)typed(arg(0),Kind::Device);
        }
        else if(symbol=="GenerateMips"){graphics_handled=true;auto context=typed(arg(0),Kind::Context);const auto view=view_of(arg(1));submit(context,{[view](auto& native){native.graphics_mips(view);}});}
        else if(symbol=="ResolveSubresource"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context),destination=object(arg(1)).identity,source=object(arg(3)).identity;
            require(destination->device==context->device && source->device==context->device && bool(destination->resource) && bool(source->resource));
            require(destination->resource->desc.dimension==3 && word(destination->desc,28)==0 && !destination->subresource_maps.contains(u32(2)) && !source->subresource_maps.contains(u32(4)) && !destination->offered && !source->offered);
            const auto dst=subresource(destination,u32(2)),src=subresource(source,u32(4));const auto format=u32(5);submit(context,{[dst,src,format](auto& native){native.graphics_resolve(dst,src,format);}});
        }else if(symbol=="CheckFormatSupport" && u32(1)!=103){
            graphics_handled=true;auto device=typed(arg(0),Kind::Device);require(bool(arg(2)));const auto f=u32(1);const auto support=format_support(device,f);
            if(!support)result=not_supported;
            memory.store(GuestAddress{arg(2)},32,support.value_or(0));
            if(std::getenv("X64ARM_TRACE_GRAPHICS_STATE"))std::fprintf(stderr,"[d3d11_caps] format=%u support=0x%x\n",f,support.value_or(0));
        }else if(symbol=="CheckMultisampleQualityLevels"){
            graphics_handled=true;auto device=typed(arg(0),Kind::Device);require(bool(arg(3)));const auto quality=device->native->graphics_samples_supported(u32(1),u32(2))?1U:0U;
            memory.store(GuestAddress{arg(3)},32,quality);if(!u32(2) || u32(2)>32)result=invalid;
            if(std::getenv("X64ARM_TRACE_GRAPHICS_STATE"))std::fprintf(stderr,"[d3d11_caps] format=%u samples=%u quality=%u\n",u32(1),u32(2),quality);
        }
        else if(symbol=="BlendGetDesc1"){
            // D3D11_BLEND_DESC1：每個 RT 補 LogicOpEnable=FALSE、LogicOp=NOOP（不支援邏輯運算混合）。
            graphics_handled=true;const auto& desc=typed(arg(0),Kind::Blend)->desc;require(desc.size()>=264);std::vector<std::uint8_t> out(328);put_word(out,0,word(desc,0));put_word(out,4,word(desc,4));
            for(unsigned i=0;i<8;++i){const auto in=8+i*32,at=8+i*40;put_word(out,at,word(desc,in));for(unsigned j=0;j<6;++j)put_word(out,at+8+j*4,word(desc,in+4+j*4));put_word(out,at+32,4);out[at+36]=desc[in+28];}
            memory.write(GuestAddress{arg(1)},out);
        }else if(symbol=="RasterGetDesc1" || symbol=="RasterGetDesc2"){
            // ForcedSampleCount 與 ConservativeRaster 建立時只接受 0。
            graphics_handled=true;auto desc=typed(arg(0),Kind::Raster)->desc;desc.resize(symbol=="RasterGetDesc1"?44:48);memory.write(GuestAddress{arg(1)},desc);
        }else if(symbol=="Texture3DGetDesc1"){
            graphics_handled=true;auto desc=typed(arg(0),Kind::Texture3D)->desc;desc.resize(40);memory.write(GuestAddress{arg(1)},desc);
        }else if(symbol=="ViewGetDesc1"){
            // *_DESC1 只在 TEXTURE2D／TEXTURE2DARRAY 多 PlaneSlice（恆為 0），其餘維度原樣並補長度。
            graphics_handled=true;const auto& value=object(arg(0));require(value.kind==Kind::ShaderResource || value.kind==Kind::RenderTarget || value.kind==Kind::Unordered);
            const bool srv=value.kind==Kind::ShaderResource;auto desc=value.identity->desc;desc.resize(srv?24:20);std::vector<std::uint8_t> out(srv?28:24);
            const auto dimension=word(desc,4);const unsigned keep=dimension==4?(srv?16U:12U):(srv?24U:20U);
            std::copy(desc.begin(),desc.begin()+keep,out.begin());memory.write(GuestAddress{arg(1)},out);
        }else if(symbol=="QueryGetDesc1"){
            graphics_handled=true;auto id=typed(arg(0),Kind::Query);auto desc=id->desc;desc.resize(12);put_word(desc,8,id->query_fields->query_context);memory.write(GuestAddress{arg(1)},desc);
        }else if(symbol=="CheckMultisampleQualityLevels1"){
            // TILED_RESOURCE 查詢：不支援 tiled resources，品質等級 0（一般查詢已轉接到 11.0）。
            graphics_handled=true;(void)typed(arg(0),Kind::Device);memory.check(GuestAddress{arg(4)},4,Access::Write);memory.store(GuestAddress{arg(4)},32,0);
        }else if(symbol=="GetResourceTiling"){
            // 非 tiled 資源：磚數、packed mip 與磚形狀皆為 0，子資源磚資訊數量回 0。
            graphics_handled=true;auto device=typed(arg(0),Kind::Device);const auto resource=object(arg(1)).identity;require(resource_kind(object(arg(1)).kind) && resource->device==device->root);
            if(arg(2))memory.store(GuestAddress{arg(2)},32,0);
            if(arg(3))memory.write(GuestAddress{arg(3)},std::vector<std::uint8_t>(12));
            if(arg(4))memory.write(GuestAddress{arg(4)},std::vector<std::uint8_t>(12));
            if(arg(5))memory.store(GuestAddress{arg(5)},32,0);
        }else if(symbol=="RegisterDeviceRemovedEvent" || symbol=="UnregisterDeviceRemoved"){
            // 共用 Metal 裝置在程序存活期間不會被移除，登記的事件不會觸發；仍驗證事件並配發 cookie。
            graphics_handled=true;(void)typed(arg(0),Kind::Device);
            if(symbol=="RegisterDeviceRemovedEvent"){
                static std::uint32_t next_removed_cookie=1;const auto event=runtime_.wait_objects.find(arg(1));
                if(!arg(2) || event==runtime_.wait_objects.end() || event->second.kind!=WaitObject::Kind::Event)result=invalid;
                else{memory.check(GuestAddress{arg(2)},4,Access::Write);memory.store(GuestAddress{arg(2)},32,next_removed_cookie++);}
            }
        }else if(symbol=="CreateFence" || symbol=="OpenSharedFence"){
            // 不建立跨程序共享 fence（SHARED／SHARED_CROSS_ADAPTER 回 DXGI_ERROR_UNSUPPORTED），因此也沒有可開啟的共享 handle。
            graphics_handled=true;auto device=typed(arg(0),Kind::Device);const bool creating=symbol=="CreateFence";const unsigned out=creating?4U:3U;
            if(arg(out)){output(out);write_pointer(arg(out),0);}
            const auto guid=read_guid(memory,arg(creating?3U:2U));
            if(!creating || !arg(out))result=invalid;
            // D3D11_FENCE_FLAG：NONE＝0x1（與 D3D12 的 0 不同）、SHARED 0x2、SHARED_CROSS_ADAPTER 0x4、NON_MONITORED 0x8。
            else if(u32(2)&~9U)result=(u32(2)&6U) && !(u32(2)&~15U)?not_supported:invalid;
            else if(guid!=IID_ID3D11Fence && guid!=IID_IUnknown && guid!=IID_ID3D11DeviceChild)result=no_interface;
            else{auto id=create(Kind::Fence,device->root);id->query_fields->fence_value=arg(1);write_pointer(arg(out),id->root);}
        }else if(symbol=="FenceGetCompletedValue"){
            graphics_handled=true;poll_gpu_signals(memory);const auto value=typed(arg(0),Kind::Fence)->query_fields->fence_value;result=value;if(x86_)state.reg(Gpr::Rdx)=value>>32;
        }else if(symbol=="FenceSetEventOnCompletion"){
            graphics_handled=true;poll_gpu_signals(memory);auto fence=typed(arg(0),Kind::Fence);const auto value=arg(1),handle=arg(2);const auto event=runtime_.wait_objects.find(handle);
            if(event==runtime_.wait_objects.end() || event->second.kind!=WaitObject::Kind::Event)result=invalid;
            else if(value<=fence->query_fields->fence_value)event->second.set_signal(true);
            else{require(fence->query_fields->fence_events.size()<4096);fence->query_fields->fence_events.emplace_back(value,handle);}
        }else if(symbol=="FenceCreateSharedHandle"){
            graphics_handled=true;(void)typed(arg(0),Kind::Fence);if(arg(4)){memory.check(GuestAddress{arg(4)},pointer_size,Access::Write);write_pointer(arg(4),0);}result=invalid;
        }else if(symbol=="Signal" || symbol=="Wait"){
            // 單一 Metal 佇列：Signal 提交先前的命令但不等 GPU（與 D3D12 共用 GPU 完成通知），完成後才更新 fence 並觸發已到達的事件；
            // Wait 依佇列順序不需額外等待。
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);auto fence=typed(arg(1),Kind::Fence);require(!context->context_type && fence->device==context->device);
            if(symbol=="Signal"){
                queue_gpu_signal(memory,context->native->graphics_fence(),fence->device,[this,fence,value=arg(2)](GuestMemory&){
                    fence->query_fields->fence_value=value;
                    std::erase_if(fence->query_fields->fence_events,[&](const auto& item){if(item.first>fence->query_fields->fence_value)return false;
                        fence->query_fields->fence_delivery.deliver(runtime_.wait_objects,item.second);return true;});
                },true,true,[this,fence,value=arg(2)]{return gpu_event_undelivered(fence->query_fields->fence_delivery,fence->query_fields->fence_events,value);});
            }
        }else if(symbol=="DiscardResource" || symbol=="DiscardView" || symbol=="DiscardView1"){
            // 捨棄只允許內容變為未定義；保留原內容同樣符合語義（D3D11_OPTIONS 回報 DiscardAPIsSeenByDriver=FALSE）。
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);const auto& value=object(arg(1));
            require(symbol=="DiscardResource"?resource_kind(value.kind):graphics_view_kind(value.kind));require(value.identity->device==context->device);
            if(symbol=="DiscardView1")require(!u32(3) || arg(2));
        }else if(symbol=="ClearView"){
            // RTV 以清除色、UAV 以浮點值轉格式。有矩形時與 D3D12 的矩形 UAV 清除相同：清暫存資源後逐矩形複製，其餘像素保持原值。
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);const auto& value=object(arg(1));
            require((value.kind==Kind::RenderTarget || value.kind==Kind::Unordered) && value.identity->device==context->device);
            const bool render_target=value.kind==Kind::RenderTarget;const auto view=view_of(arg(1));std::array<float,4> color{};
            {const auto bytes=read_bytes(memory,arg(2),16);std::memcpy(color.data(),bytes.data(),16);}
            require(!u32(4) || arg(3));require(u32(4)<=4096);std::vector<std::array<std::int32_t,4>> rects(u32(4));
            for(unsigned i=0;i<rects.size();++i){const auto bytes=read_bytes(memory,arg(3)+i*16,16);std::memcpy(rects[i].data(),bytes.data(),16);}
            const auto flags=render_target && rects.empty()?clear_tracking(context,view):0U;
            submit(context,{[view,color,rects,render_target,flags](auto& native){
                std::array<std::uint32_t,4> bits{};std::memcpy(bits.data(),color.data(),16);
                const auto clear=[&](const GraphicsView& target){if(render_target)native.graphics_clear(target,color,flags);else (void)native.graphics_clear_unordered(target,bits,true);};
                if(rects.empty()){clear(view);return;}
                const auto& desc=view.resource->desc;
                if(desc.dimension==1){
                    const auto element=std::max(1U,graphics_format_bytes(view.format?view.format:desc.format));const auto width=view.count/element;
                    for(const auto& r:rects){const auto x=static_cast<std::uint32_t>(std::clamp<std::int64_t>(r[0],0,width)),right=static_cast<std::uint32_t>(std::clamp<std::int64_t>(r[2],0,width));
                        if(x<right){auto region=view;region.first+=x*element;region.count=(right-x)*element;clear(region);}}
                    return;
                }
                GraphicsView cleared=view;cleared.resource=native.graphics_resource(desc);clear(cleared);
                const auto width=std::max(1U,desc.width>>view.level),height=std::max(1U,desc.height>>view.level);
                for(const auto& r:rects){
                    const auto x=static_cast<std::uint32_t>(std::clamp<std::int64_t>(r[0],0,width)),y=static_cast<std::uint32_t>(std::clamp<std::int64_t>(r[1],0,height));
                    const auto right=static_cast<std::uint32_t>(std::clamp<std::int64_t>(r[2],0,width)),bottom=static_cast<std::uint32_t>(std::clamp<std::int64_t>(r[3],0,height));
                    if(x<right && y<bottom)native.graphics_copy(view,cleared,{x,y,0},{x,y,0,right,bottom,1});
                }
            }});
        }else if(symbol=="UpdateTileMappings" || symbol=="CopyTileMappings" || symbol=="ResizeTilePool"){
            // 沒有 tiled resources 與 tile pool（D3D11_OPTIONS1 TiledResourcesTier=0），參數必然無效。
            graphics_handled=true;(void)typed(arg(0),Kind::Context);result=invalid;
        }else if(symbol=="CopyTiles" || symbol=="UpdateTiles" || symbol=="TiledResourceBarrier"){
            // 非 tiled 資源的磚操作由 runtime 丟棄；屏障沒有 tiled 存取需要排序。
            graphics_handled=true;(void)typed(arg(0),Kind::Context);
        }else if(symbol=="IsAnnotationEnabled"){graphics_handled=true;(void)typed(arg(0),Kind::Context);result=0;}
        else if(symbol=="SetMarkerInt" || symbol=="BeginEventInt" || symbol=="EndEvent"){graphics_handled=true;(void)typed(arg(0),Kind::Context);}
        else if(symbol=="AnnotationBeginEvent" || symbol=="AnnotationEndEvent" || symbol=="AnnotationSetMarker" || symbol=="AnnotationGetStatus"){
            // 沒有附加 PIX 等分析工具：BeginEvent／EndEvent 回 -1、GetStatus 回 FALSE，標記不記錄。
            graphics_handled=true;(void)typed(arg(0),Kind::Annotation);result=symbol=="AnnotationBeginEvent" || symbol=="AnnotationEndEvent"?UINT32_MAX:0;
        }else if(symbol=="Flush1"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);require(u32(1)<=4);
            if(!context->context_type){
                if(arg(2)){const auto event=runtime_.wait_objects.find(arg(2));require(event!=runtime_.wait_objects.end() && event->second.kind==WaitObject::Kind::Event);
                    context->native->graphics_flush(true);event->second.set_signal(true);}
                else flush_explicit(context);
            }
        }else if(symbol=="SetHardwareProtectionState"){graphics_handled=true;typed(arg(0),Kind::Context)->hardware_protection=u32(1)!=0;}
        else if(symbol=="GetHardwareProtectionState"){
            graphics_handled=true;auto context=typed(arg(0),Kind::Context);memory.check(GuestAddress{arg(1)},4,Access::Write);memory.store(GuestAddress{arg(1)},32,context->hardware_protection?1:0);
        }else if(symbol=="OpenSharedResourceByName"){
            // 不建立具名共享資源；與 Windows 名稱不存在時相同。
            graphics_handled=true;(void)typed(arg(0),Kind::Device);if(arg(4)){output(4);write_pointer(arg(4),0);}result=0x80070002U;
        }
        else if(symbol=="CheckFeatureSupport"){
            graphics_handled=true;auto device=typed(arg(0),Kind::Device);const auto feature=u32(1),size=u32(3);require(size<=256);std::vector<std::uint8_t> data(size);
            const auto words=[&](std::initializer_list<std::uint32_t> values){if(size!=values.size()*4){result=invalid;return;}unsigned at=0;for(const auto value:values){put_word(data,at,value);at+=4;}};
            switch(feature){
            case 0:words({1,1});break; // THREADING：並行建立與 command list
            case 1:words({0});break; // DOUBLES：Metal 著色器沒有雙精度
            case 2:case 3:{
                if(size!=8){result=invalid;break;}const auto format=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));put_word(data,0,format);
                if(feature==2){const auto support=format_support(device,format);put_word(data,4,support.value_or(0));if(!support)result=not_supported;}
                else put_word(data,4,format_support2(device,format));
                break;}
            case 4:words({1});break; // D3D10_X_HARDWARE_OPTIONS：cs_4_x
            // D3D11_OPTIONS：捨棄 API（DiscardResource／DiscardView 是提示，接受即可）、ClearView、常數緩衝部分更新與位移、動態常數緩衝／SRV 緩衝 NO_OVERWRITE；
            // 邏輯運算與複製旗標不交給驅動。DiscardAPIsSeenByDriver 在 Windows 8 以後的驅動普遍為真：3DMark Sky Diver 只在它為真時才取得
            // ID3D11DeviceContext1，卻依 ConstantBufferOffsetting 決定是否呼叫 *SetConstantBuffers1，兩者不一致會用到空指標。
            case 5:if(legacy_format_caps)words({0,0,0,0,0,0,0,0,0,0,0,0,0,0});else words({0,0,1,0,1,0,1,1,1,1,0,0,0,0});break;
            case 6:words({0});break; // ARCHITECTURE_INFO
            case 7:words({1});break; // D3D9_OPTIONS：完整非 2 冪紋理
            case 8:words({0,0});break; // 最小精度：一律以 32 位元執行
            case 9:words({1});break; // D3D9_SHADOW_SUPPORT：深度比較取樣
            case 10:words({0,0,0,0});break; // OPTIONS1：無 tiled resources、min/max 濾波、深度 ClearView、預設緩衝映射
            case 11:words({1});break; // D3D9_SIMPLE_INSTANCING_SUPPORT
            case 12:words({0});break; // MARKER_SUPPORT
            case 13:words({1,1,1,1});break; // D3D9_OPTIONS1
            case 14:words({!legacy_format_caps && device->native->graphics_stencil_ref_supported()?1U:0U,!legacy_format_caps && device->native->graphics_typed_uav_load_supported()?1U:0U,!legacy_format_caps && device->native->graphics_rasterizer_ordered_supported()?1U:0U,0,0,0,0,0});break; // OPTIONS2：像素著色器輸出模板參考值、型別化 UAV 讀取、ROV；無保守光柵化、tiled、預設紋理映射與標準 swizzle
            case 15:case 17:case 18:case 19:words({0});break; // OPTIONS3、OPTIONS4、SHADER_CACHE、OPTIONS5
            case 16:words({32,40});break; // GPU 虛擬位址：每資源 32 位元、每程序 40 位元
            case 20:words({0,0});break; // DISPLAYABLE
            default:result=invalid;break;
            }
            if(!result || result==not_supported)memory.write(GuestAddress{arg(2)},data);
        }
        else if(symbol=="CheckCounterInfo"){
            // 不提供裝置相依計數器：LastDeviceDependentCounter=0、可同時啟用 0 個、可偵測平行單元 1。
            graphics_handled=true;(void)typed(arg(0),Kind::Device);if(arg(1)){std::vector<std::uint8_t> info(12);put_word(info,8,1);memory.write(GuestAddress{arg(1)},info);}
        }else if(symbol=="CreateCounter" || symbol=="CheckCounter"){
            // D3D11 只剩裝置相依計數器（>=D3D11_COUNTER_DEVICE_DEPENDENT_0），CheckCounterInfo 回報 0 個：
            // 合法描述回 DXGI_ERROR_UNSUPPORTED，其餘 E_INVALIDARG；輸出介面清為 NULL。
            graphics_handled=true;(void)typed(arg(0),Kind::Device);if(symbol=="CreateCounter" && arg(2)){output(2);write_pointer(arg(2),0);}
            const auto counter=arg(1)?static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)},32)):0U;
            const auto flags=arg(1) && symbol=="CreateCounter"?static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)+4},32)):0U;
            result=arg(1) && counter>=0x40000000U && !flags?not_supported:invalid;
        }else if(symbol=="SetExceptionMode"){graphics_handled=true;auto device=typed(arg(0),Kind::Device);if(u32(1)&~1U)result=invalid;else device->exception_mode=u32(1);}
        else if(symbol=="GetExceptionMode"){graphics_handled=true;result=typed(arg(0),Kind::Device)->exception_mode;}
        else if(symbol=="CreateQuery" || symbol=="CreatePredicate"){
            graphics_handled=true;auto device=typed(arg(0),Kind::Device);if(arg(2)){output(2);write_pointer(arg(2),0);}auto desc=read_bytes(memory,arg(1),8);const auto type=word(desc,0);require(symbol!="CreatePredicate" || type==5 || type==7 || (type>=12 && type<=15));require(!(word(desc,4)&~1U) && (!word(desc,4) || type==5));if(((type==2 || type==3) && !device->native->graphics_timestamp_supported()) || type>15){result=not_supported;}else if(!arg(2))result=1;else{
                // 只有管線統計查詢需保存兩份快照。在建立身分前配置，重播時不再配置或更換。
                auto snapshots=type==4?std::make_unique<Identity::QueryStatistics>():nullptr;
                auto id=create(symbol=="CreatePredicate"?Kind::Predicate:Kind::Query,device->root);
                id->query_fields->query_statistics=std::move(snapshots);id->desc=desc;id->query_size=type==0 || type==5 || type==7 || type>=12?4:type==3?16:type==4?88:type>=6?16:8;id->query_fields->query_data.resize(id->query_size);if((type==1 || type==5) && !d3d11_visibility_pool_enabled()){GraphicsResourceDesc resource;resource.width=65536;id->resource=device->native->graphics_resource(resource);++bridge.resource_creations[std::string(symbol)];}write_pointer(arg(2),id->root);}
        }else if(symbol=="GetDataSize"){graphics_handled=true;result=object(arg(0)).identity->query_size;}
                else if(symbol=="DXGIGetDebugInterface1"){
            // 未安裝圖形工具（DXGI 除錯層）的 Windows 回 E_NOINTERFACE；Flags 保留須為 0。
            graphics_handled=true;output(2);write_pointer(arg(2),0);result=u32(0)?invalid:no_interface;
        }
        else if(symbol=="CreateDXGIFactory2"){
            graphics_handled=true;output(2);write_pointer(arg(2),0);const auto guid=read_guid(memory,arg(1));if(u32(0)&~1U)result=invalid;else if(!dxgi_factory_guid(guid) && guid!=IID_IUnknown)result=no_interface;else write_pointer(arg(2),create(Kind::Factory)->root);
        }else if(symbol=="GetAdapter"){
            graphics_handled=true;auto device=typed(arg(0),Kind::DxgiDevice);output(1);const auto adapter=device_adapter(device);hold(adapter);write_pointer(arg(1),adapter);
        }else if(symbol=="DxgiSubGetDevice"){
            graphics_handled=true;auto id=object(arg(0)).identity;output(2);const auto guid=read_guid(memory,arg(1));write_pointer(arg(2),0);
            std::uint64_t pointer=0;if(guid==IID_IUnknown || (object(id->device).identity->api10?(guid==d3d10_guid::IID_ID3D10Device || guid==d3d10_guid::IID_ID3D10Device1):guid==IID_ID3D11Device))pointer=id->device;
            else if(dxgi_device_guid(guid) || guid==IID_IDXGIObject)pointer=interface(object(id->device).identity,Kind::DxgiDevice);
            if(!pointer)result=no_interface;else {hold(pointer);write_pointer(arg(2),pointer);}
        }else if(symbol=="CreateSwapChain" || symbol=="CreateSwapChainForHwnd"){
            graphics_handled=true;const bool modern=symbol=="CreateSwapChainForHwnd";
            // D3D12 以命令佇列作為交換鏈的裝置；由 D3D12 模組建立翻轉模型交換鏈。
            if(d3d12_queue(arg(1))){
                // invoke_d3d12 會寫回返回值並彈出呼叫框架：之後不能再讀堆疊參數，先取出。
                const auto factory=arg(0),description=arg(modern?3:2),window=modern?arg(2):0,fullscreen_desc=modern?arg(4):0,restricted=modern?arg(5):0,created_at=arg(modern?6:3);
                const auto exit=invoke_d3d12(state,memory,WindowsServiceDescriptor{"internal-d3d12",modern?"DXGI.CreateSwapChainForHwnd":"DXGI.CreateSwapChain",modern?7U:4U});
                if(exit || state.reg(Gpr::Rax) || !created_at)return exit;
                // 交換鏈的 DXGI 顯示狀態（全螢幕、目標模式、輸出、限制輸出、父工廠）由本橋接層的顯示身分保存，與 D3D11 交換鏈共用實作。
                // 建立時要求全螢幕而無法進入：維持視窗模式並回 DXGI_STATUS_OCCLUDED。
                const auto created=memory.load(GuestAddress{created_at},pointer_bits);
                if(created)try{
                    bool occluded=false;(void)typed(factory,Kind::Factory);
                    bridge.display_swaps[created]=make_swap(nullptr,factory,description,window,modern,fullscreen_desc,restricted,&occluded);
                    if(occluded)state.reg(Gpr::Rax)=0x087a0001U;
                }catch(const std::exception& error){
                    // 顯示身分建立失敗不影響交換鏈本身的繪製與呈現；之後的顯示家族方法回 E_INVALIDARG。
                    bridge.last_error=error.what();runtime_.module_events.push_back(std::string("d3d12_note=交換鏈顯示身分建立失敗：")+error.what());
                }
                return exit;
            }
            auto factory=typed(arg(0),Kind::Factory),device=object(arg(1)).identity;require(device->kind==Kind::Device);const auto out=modern?6U:3U;output(out);write_pointer(arg(out),0);auto swap=make_swap(device,factory->root,arg(modern?3:2),modern?arg(2):0,modern,modern?arg(4):0,modern?arg(5):0);write_pointer(arg(out),swap->root);
        }else if(symbol=="CreateSwapChainForComposition"){
            // 沒有 HWND 的翻轉模型交換鏈：內容由 DirectComposition 視覺取用，或經合成層直接繫結到視窗。
            // D3D12 命令佇列的合成交換鏈尚未承接，回 DXGI_ERROR_UNSUPPORTED。
            graphics_handled=true;auto factory=typed(arg(0),Kind::Factory);output(4);write_pointer(arg(4),0);
            if(d3d12_queue(arg(1)))result=0x887a0004U;
            else{auto device=object(arg(1)).identity;require(device->kind==Kind::Device);auto swap=make_swap(device,factory->root,arg(2),0,true,0,arg(3),nullptr,true);write_pointer(arg(4),swap->root);}
        }else if(symbol=="MakeWindowAssociation" || symbol=="GetWindowAssociation"){
            graphics_handled=true;auto factory=typed(arg(0),Kind::Factory);if(symbol=="MakeWindowAssociation"){require(!arg(1) || gui_.windows.contains(arg(1)) || shared_gui_window(arg(1)).has_value());require(!(u32(2)&~7U));factory->window=arg(1);}else write_pointer(arg(1),factory->window);
        }else if(symbol=="GetBuffer"){
            graphics_handled=true;auto swap=typed(arg(0),Kind::SwapChain);output(3);write_pointer(arg(3),0);
            const auto guid=read_guid(memory,arg(2));const auto& buffers=swap->bindings.at("Backbuffers");
            if(u32(1)>=buffers.size())result=invalid;
            else{
                auto pointer=buffers[u32(1)];
                const bool api10=object(swap->device).identity->api10;
                if(guid==IID_IDXGISurface)pointer=interface(object(pointer).identity,Kind::DxgiSurface);
                else if(guid!=IID_IUnknown && (api10?(guid!=d3d10_guid::IID_ID3D10Texture2D && guid!=d3d10_guid::IID_ID3D10Resource):
                                                   (guid!=IID_ID3D11Texture2D && guid!=IID_ID3D11Resource)))result=no_interface;
                if(!result){hold(pointer);write_pointer(arg(3),pointer);}
            }
        }else if(symbol=="Present" || symbol=="Present1"){
#include "d3d11_graphics_present.inc"
        }else if(symbol=="SwapGetDesc"){graphics_handled=true;memory.write(GuestAddress{arg(1)},typed(arg(0),Kind::SwapChain)->desc);}
        else if(symbol=="SwapGetDesc1"){
            graphics_handled=true;auto swap=typed(arg(0),Kind::SwapChain);std::vector<std::uint8_t> desc(48);put_word(desc,0,word(swap->desc,0));put_word(desc,4,word(swap->desc,4));put_word(desc,8,word(swap->desc,16));put_word(desc,16,word(swap->desc,28));put_word(desc,20,word(swap->desc,32));put_word(desc,24,word(swap->desc,36));put_word(desc,28,word(swap->desc,40));put_word(desc,36,word(swap->desc,x86_?52:60));put_word(desc,40,3);put_word(desc,44,word(swap->desc,x86_?56:64));memory.write(GuestAddress{arg(1)},desc);
        }else if(symbol=="ResizeBuffers"){
            graphics_handled=true;auto swap=typed(arg(0),Kind::SwapChain);
            if(bool(u32(5)&0x40U)!=swap->swap_fields->presentation->waitable)
                throw WindowPresentationFault("ResizeBuffers 不得改變交換鏈的等待物件旗標");
            if(std::getenv("X64ARM_TRACE_DXGI_STATE")){
                std::fprintf(stderr,"[dxgi] resize request count=%u size=%ux%u format=%u flags=%x window=%llx buffers=",u32(1),u32(2),u32(3),u32(4),u32(5),static_cast<unsigned long long>(swap->window));
                for(auto ptr:swap->bindings.at("Backbuffers"))std::fprintf(stderr," %llx:%u/%u",static_cast<unsigned long long>(ptr),reference_count(memory,*object(ptr).identity),object(ptr).identity->internal_references);
                std::fprintf(stderr,"\n");
                // 只在診斷模式列出實際持有者，區分客體直接引用、檢視及管線綁定。
                const auto& buffers=swap->bindings.at("Backbuffers");
                for(const auto& [pointer,entry]:bridge.objects){
                    const auto& id=*entry.identity;if(pointer!=id.root)continue;
                    if(id.texture && std::find(buffers.begin(),buffers.end(),id.texture)!=buffers.end())
                        std::fprintf(stderr,"[dxgi] backbuffer view=%llx kind=%u refs=%u texture=%llx\n",static_cast<unsigned long long>(pointer),static_cast<unsigned>(entry.kind),reference_count(memory,id),static_cast<unsigned long long>(id.texture));
                    for(const auto& [name,values]:id.bindings)for(const auto value:values)if(value){
                        const auto& bound=*object(value).identity;
                        if(std::find(buffers.begin(),buffers.end(),value)!=buffers.end() || (bound.texture && std::find(buffers.begin(),buffers.end(),bound.texture)!=buffers.end()))
                            std::fprintf(stderr,"[dxgi] backbuffer owner=%llx kind=%u refs=%u binding=%s value=%llx weak=%u\n",static_cast<unsigned long long>(pointer),static_cast<unsigned>(entry.kind),reference_count(memory,id),name.c_str(),static_cast<unsigned long long>(value),static_cast<unsigned>(id.weak_bindings));
                    }
                }
            }
            // 客體仍持有資源或檢視介面時，在改動描述／綁定／GPU 資源前拒絕。
            // 管線內部保有的零外部引用檢視另有生命週期：重建交換鏈後仍能存取舊資源，
            // 待客體解除綁定才銷毀；不能把內部持有誤當成未釋放的 COM 介面。
            for(auto ptr:swap->bindings.at("Backbuffers")){
                const auto buffer=object(ptr).identity;
                if(reference_count(memory,*buffer))throw WindowPresentationFault("ResizeBuffers 的後方緩衝仍有外部引用");
                for(const auto& [pointer,entry]:bridge.objects){
                    const auto& view=*entry.identity;
                    if(pointer==view.root && view.texture && object(view.texture).identity==buffer && reference_count(memory,view))
                        throw WindowPresentationFault("ResizeBuffers 的後方緩衝檢視仍有外部引用");
                }
            }
            const bool detached=swap->swap_fields->composition && !gui_.windows.contains(swap->window);const auto remote=detached || gui_.windows.contains(swap->window)?std::nullopt:shared_gui_window(swap->window);require(detached || gui_.windows.contains(swap->window) || remote.has_value());const auto count=u32(1)?u32(1):word(swap->desc,40),width=u32(2)?u32(2):(detached?word(swap->desc,0):remote?remote->width:gui_.windows.at(swap->window).width),height=u32(3)?u32(3):(detached?word(swap->desc,4):remote?remote->height:gui_.windows.at(swap->window).height),format=u32(4)?u32(4):word(swap->desc,16);swap_buffers(swap,width,height,format,count,word(swap->desc,36),word(swap->desc,28));put_word(swap->desc,0,width);put_word(swap->desc,4,height);put_word(swap->desc,16,format);put_word(swap->desc,40,count);put_word(swap->desc,x86_?56:64,u32(5));
        }else if(symbol=="GetHwnd"){graphics_handled=true;auto swap=typed(arg(0),Kind::SwapChain);if(swap->swap_fields->composition){write_pointer(arg(1),0);result=0x887a0001U;}else write_pointer(arg(1),swap->window);}
        else if(symbol=="GetLastPresentCount"){graphics_handled=true;memory.store(GuestAddress{arg(1)},32,typed(arg(0),Kind::SwapChain)->frames);}
        else if(symbol=="GetFrameStatistics"){
            // 依目前顯示模式的更新率，把最後一次 Present 對齊到其後的第一個 vblank；尚未呈現時統計不連續。
            graphics_handled=true;auto swap=typed(arg(0),Kind::SwapChain);
            if(!arg(1))result=invalid;
            else if(!swap->frames)result=0x887a000bU;
            else{
                std::uint64_t numerator=60,denominator=1;
                if(native_gui_)if(const auto mode=native_gui_->current_display_mode();mode && mode->refresh_numerator && mode->refresh_denominator){numerator=mode->refresh_numerator;denominator=mode->refresh_denominator;}
                const auto stats=detail::dxgi_frame_statistics(swap->frames,swap->swap_fields->present_ticks,numerator,denominator);
                memory.write(GuestAddress{arg(1)},stats);
            }
        }else if(symbol=="GetCoreWindow"){
            // HWND 交換鏈沒有 CoreWindow。
            graphics_handled=true;(void)typed(arg(0),Kind::SwapChain);output(2);write_pointer(arg(2),0);result=0x887a0001U;
        }else if(symbol=="IsTemporaryMonoSupported"){graphics_handled=true;(void)typed(arg(0),Kind::SwapChain);result=0;}
        else if(symbol=="SetBackgroundColor" || symbol=="GetBackgroundColor"){
            graphics_handled=true;auto swap=typed(arg(0),Kind::SwapChain);
            if(!arg(1))result=invalid;
            else if(symbol=="SetBackgroundColor")memory.read(GuestAddress{arg(1)},swap->swap_fields->background_color);
            else memory.write(GuestAddress{arg(1)},swap->swap_fields->background_color);
        }else if(symbol=="SetRotation"){
            // 呈現路徑不旋轉輸出；只接受 IDENTITY，其他方向依不支援的交換鏈回 DXGI_ERROR_INVALID_CALL。
            graphics_handled=true;auto swap=typed(arg(0),Kind::SwapChain);
            if(!u32(1) || u32(1)>4)result=invalid;else if(u32(1)!=1)result=0x887a0001U;else swap->swap_fields->rotation=1;
        }else if(symbol=="GetRotation"){
            graphics_handled=true;auto swap=typed(arg(0),Kind::SwapChain);if(!arg(1))result=invalid;else memory.store(GuestAddress{arg(1)},32,swap->swap_fields->rotation);
        }
        else if(symbol=="SetSourceSize" || symbol=="GetSourceSize" || symbol=="SwapSetMaximumFrameLatency" ||
                symbol=="SwapGetMaximumFrameLatency" || symbol=="GetFrameLatencyWaitableObject" ||
                symbol=="SetMatrixTransform" || symbol=="GetMatrixTransform"){
            graphics_handled=true;
            const auto swap=typed(arg(0),Kind::SwapChain);
            auto& area=*swap->swap_fields->presentation;
            if(symbol=="SetSourceSize"){
                const auto width=u32(1),height=u32(2);
                require(width && height && width<=word(swap->desc,0) && height<=word(swap->desc,4));
                if(width!=area.width || height!=area.height){
                    // 一般視窗只縮放實際呈現的區域，保留完整的後方緩衝及 Present1 歷史。
                    // 合成交換鏈的裁切和縮放在視覺樹提交時由同一張材質完成。
                    std::shared_ptr<GraphicsResource> cropped;
                    if(!swap->swap_fields->composition){
                        if(width!=word(swap->desc,0) || height!=word(swap->desc,4)){
                            auto desc=view_of(swap->bindings.at("Backbuffers")[0]).resource->desc;
                            desc.width=width;desc.height=height;desc.samples=1;desc.levels=desc.layers=1;desc.bind=0x28;
                            cropped=swap->native->graphics_resource(desc);
                        }
                        if(gui_.windows.contains(swap->window))
                            swap->native->drawable(native_gui_?claim_graphics_view(swap->window):nullptr,width,height);
                    }
                    area.cropped=std::move(cropped);area.width=width;area.height=height;
                }
            }else if(symbol=="GetSourceSize"){
                require(arg(1) && arg(2));
                memory.check(GuestAddress{arg(1)},4,Access::Write);
                memory.check(GuestAddress{arg(2)},4,Access::Write);
                memory.store(GuestAddress{arg(1)},32,area.width);
                memory.store(GuestAddress{arg(2)},32,area.height);
            }else if(symbol=="SetMatrixTransform" || symbol=="GetMatrixTransform"){
                if(!swap->swap_fields->composition)result=0x887a0001U;
                else if(!arg(1))result=invalid;
                else if(symbol=="SetMatrixTransform"){
                    std::array<float,6> m{};
                    const auto data=read_bytes(memory,arg(1),sizeof(m));
                    std::memcpy(m.data(),data.data(),sizeof(m));
                    require(m[1]==0 && m[2]==0 && std::ranges::all_of(m,[](float v){return std::isfinite(v);}));
                    area.matrix=m;
                }else memory.write(GuestAddress{arg(1)},{reinterpret_cast<const std::uint8_t*>(area.matrix.data()),sizeof(area.matrix)});
            }else if(symbol=="GetFrameLatencyWaitableObject"){
                // 各次取得的 handle 可各自關閉，等待的額度仍共用。最後一個關閉後可以重建。
                result=0;
                if(area.waitable && runtime_.wait_objects.size()<process_handle_limit){
                    const auto handle=runtime_.allocate_wait_handle();
                    if(!area.semaphore || !runtime_.wait_states.contains(area.semaphore)){
                        area.retire();
                        WaitObject state_object;
                        state_object.kind=WaitObject::Kind::Semaphore;
                        state_object.maximum=area.latency;
                        state_object.count=area.latency-static_cast<std::uint32_t>(std::min<std::size_t>(area.latency,area.pending.size()));
                        runtime_.wait_states.emplace(handle,std::move(state_object));
                        area.semaphore=handle;
                    }
                    WaitObject item;item.kind=WaitObject::Kind::Semaphore;item.identity=area.semaphore;
                    runtime_.wait_objects.emplace(handle,std::move(item));
                    result=handle;
                }
            }else if(!area.waitable)result=0x887a0001U;
            else if(symbol=="SwapSetMaximumFrameLatency"){
                const auto limit=u32(1);
                require(limit>=1 && limit<=16);
                if(const auto found=runtime_.wait_states.find(area.semaphore);found!=runtime_.wait_states.end()){
                    auto& semaphore=found->second;
                    const auto used=area.latency-std::min(semaphore.count,area.latency);
                    semaphore.maximum=limit;semaphore.count=limit-std::min(used,limit);
                }
                area.latency=limit;
            }else if(!arg(1))result=invalid;
            else memory.store(GuestAddress{arg(1)},32,area.latency);
        }
        else if(symbol=="SetGPUThreadPriority" || symbol=="GetGPUThreadPriority" || symbol=="SetMaximumFrameLatency" || symbol=="GetMaximumFrameLatency"){
            graphics_handled=true;auto device=typed(arg(0),Kind::DxgiDevice);if(symbol=="SetGPUThreadPriority"){require(static_cast<std::int32_t>(u32(1))>=-7 && static_cast<std::int32_t>(u32(1))<=7);device->priority=u32(1);}else if(symbol=="GetGPUThreadPriority")memory.store(GuestAddress{arg(1)},32,device->priority);else if(symbol=="SetMaximumFrameLatency"){require(u32(1)<=16);device->slice=u32(1)?u32(1):3;}else memory.store(GuestAddress{arg(1)},32,device->slice?device->slice:3);
        }

        else if(symbol.starts_with("D3DX11CompileFrom") || symbol=="D3DCompile" || symbol=="D3DCompile2" || symbol=="D3DDisassemble" || symbol=="D3DX10DisassembleShader" || symbol=="D3DCreateBlob" || symbol=="BlobPointer" || symbol=="BlobSize" || symbol=="D3DGetInputSignatureBlob" || symbol=="D3DGetOutputSignatureBlob" || symbol=="D3DGetInputAndOutputSignatureBlob" ||
                symbol=="D3D10CompileShader" || symbol=="D3D10CompileEffectFromMemory" || symbol=="D3D10GetShaderDebugInfo" || (symbol.starts_with("D3D10Get") && symbol.ends_with("ShaderProfile")) ||
                symbol=="D3DPreprocess" || symbol=="D3DSetBlobPart" || symbol=="D3DGetBlobPart" || symbol=="D3DStripShader" || symbol=="D3DGetDebugInfo" || symbol=="D3DReadFileToBlob" ||
                symbol=="D3DCompileFromFile" || symbol=="D3DAssemble" || symbol=="D3DDisassemble10Effect" || symbol=="D3DX10DisassembleEffect" ||
                symbol=="D3DDisassembleRegion" || symbol=="D3DGetTraceInstructionOffsets" ||
                symbol.starts_with("D3DX10PreprocessShaderFrom") || symbol.starts_with("D3DX11PreprocessShaderFrom")){
            graphics_handled=true;
            const auto make_blob=[&](std::uint64_t size,std::span<const std::uint8_t> initial){
                auto id=create(Kind::Blob);
                try{
                    id->allocations.reserve(1);
                    const auto ptr=allocate_heap(memory,size);
                    if(!ptr)throw std::bad_alloc{};
                    id->allocations.push_back(ptr);
                    id->mapped=ptr;
                    id->sequence=size;
                    if(!initial.empty())memory.write(GuestAddress{ptr},initial);
                }catch(...){release(id->root);throw;}
                return id->root;
            };
            const auto blob=[&](std::span<const std::uint8_t> data){return make_blob(data.size(),data);};
            if(symbol=="BlobPointer")result=typed(arg(0),Kind::Blob)->mapped;
            else if(symbol=="BlobSize")result=typed(arg(0),Kind::Blob)->sequence;
            else if(symbol=="D3DDisassemble10Effect" || symbol=="D3DX10DisassembleEffect"){
                require(arg(2)!=0);
                output(2);
                write_pointer(arg(2),0);
                const auto found=bridge.objects.find_fast(arg(0));
                require(found!=bridge.objects.end() && found->second.kind==Kind::Effect10);
                const auto& effect=*found->second.identity;
                const auto flags=symbol=="D3DX10DisassembleEffect"?static_cast<unsigned>(u32(1)!=0):u32(1);
                const auto* pool=effect.effect_fields->effect_pool?object(effect.effect_fields->effect_pool).identity->effect_fields->effect.get():nullptr;
                auto text=fx10::disassemble(*effect.effect_fields->effect,pool,flags);
                text.push_back(0);
                write_pointer(arg(2),blob(std::span(reinterpret_cast<const std::uint8_t*>(text.data()),text.size())));
            }
            else if(symbol=="D3DDisassembleRegion"){
                require(arg(7)!=0);
                output(7);write_pointer(arg(7),0);
                if(arg(6))output(6);
                require(arg(0)!=0 && arg(1)>=4 && arg(1)<=16U*1024U*1024U);
                const auto bytes=read_bytes(memory,arg(0),static_cast<std::size_t>(arg(1)));
                const auto comment=arg(3)?read_ansi(memory,arg(3),65536):std::string{};
                auto region=shader_disassembly::region(bytes,u32(2),comment,arg(4),arg(5));
                region.text.push_back(0);
                write_pointer(arg(7),blob(std::span(reinterpret_cast<const std::uint8_t*>(region.text.data()),region.text.size())));
                if(arg(6))write_pointer(arg(6),region.finish);
            }
            else if(symbol=="D3DGetTraceInstructionOffsets"){
                require(arg(0)!=0 && arg(1)>=4 && arg(1)<=16U*1024U*1024U && !(u32(2)&~1U));
                const auto bytes=read_bytes(memory,arg(0),static_cast<std::size_t>(arg(1)));
                const auto offsets=shader_disassembly::trace_offsets(bytes,(u32(2)&1U)!=0);
                const auto start=arg(3);
                require(start<=offsets.size());
                const auto count=std::min<std::uint64_t>(arg(4),offsets.size()-start);
                if(arg(6))output(6);
                if(arg(5) && count){
                    memory.check(GuestAddress{arg(5)},count*pointer_size,Access::Write);
                    for(std::uint64_t i=0;i<count;++i)write_pointer(arg(5)+i*pointer_size,offsets[start+i]);
                }
                if(arg(6))write_pointer(arg(6),offsets.size());
            }
            else if(symbol=="D3DGetInputSignatureBlob" || symbol=="D3DGetOutputSignatureBlob" || symbol=="D3DGetInputAndOutputSignatureBlob"){
                if(!arg(0) || !arg(2) || arg(1)<32)result=0x8876086cU;
                else{
                    memory.check(GuestAddress{arg(2)},x86_?4:8,Access::Write);
                    memory.check(GuestAddress{arg(0)},arg(1),Access::Read);
                    const auto mask=symbol=="D3DGetInputSignatureBlob"?1U:symbol=="D3DGetOutputSignatureBlob"?2U:3U;
                    try{
                        const auto data=graphics_signature_blob(read_bytes(memory,arg(0),static_cast<std::size_t>(arg(1))),mask);
                        write_pointer(arg(2),blob(data));
                    }catch(const std::invalid_argument&){result=0x80004005U;}
                }
            }
            else if(symbol=="D3DDisassemble" || symbol=="D3DX10DisassembleShader"){
                output(4);write_pointer(arg(4),0);require(arg(0) && arg(1)>=4 && arg(1)<=16U*1024U*1024U);
                const auto flags=symbol=="D3DX10DisassembleShader"?static_cast<unsigned>(u32(2)!=0):u32(2);
                auto text=graphics_disassemble_shader(read_bytes(memory,arg(0),static_cast<std::size_t>(arg(1))),flags,arg(3)?read_ansi(memory,arg(3),65536):std::string{});
                text.push_back(0);write_pointer(arg(4),blob({reinterpret_cast<const std::uint8_t*>(text.data()),text.size()}));
            }
            else if(symbol=="D3DCreateBlob"){
                if(!arg(1))result=0x8876086cU;
                else{output(1);write_pointer(arg(1),make_blob(arg(0),{}));}
            }
            else if(symbol.ends_with("ShaderProfile")){
                // D3D10Get{Vertex,Pixel,Geometry}ShaderProfile(pDevice)：10.1 等級的裝置為 4_1，其他（含 NULL）為 4_0；字串常駐於程序。
                std::string level="4_0";if(arg(0) && typed(arg(0),Kind::Device)->feature_level==0xa100)level="4_1";
                const auto text=std::string(symbol=="D3D10GetVertexShaderProfile"?"vs_":symbol=="D3D10GetPixelShaderProfile"?"ps_":"gs_")+level;
                auto& cached=bridge.profile_strings[text];
                if(!cached){std::vector<std::uint8_t> bytes(text.begin(),text.end());bytes.push_back(0);cached=runtime_allocate(memory,bytes);}
                result=cached;
            }
            else if(symbol=="D3D10GetShaderDebugInfo" || symbol=="D3DGetDebugInfo"){
                // (Bytecode, Length, ppDebugInfo)：DXBC 容器中的 SDBG 區塊；沒有偵錯資訊時回 E_FAIL。
                if(!arg(0) || arg(1)<32 || !arg(2))result=0x8876086cU;
                else{
                    output(2);write_pointer(arg(2),0);
                    memory.check(GuestAddress{arg(0)},arg(1),Access::Read);
                    try{
                        const auto debug=graphics_dxbc_section(read_bytes(memory,arg(0),static_cast<std::size_t>(arg(1))),0x47424453U);
                        if(debug)write_pointer(arg(2),blob(*debug));
                        else result=0x80004005U;
                    }catch(const std::invalid_argument&){result=0x80004005U;}
                }
            }
            else if(symbol=="D3DSetBlobPart"){
                output(6);
                require(arg(0) && arg(1)>=32 && u32(2)==10 && !u32(3) && (arg(4) || !arg(5)));
                // DXBC 的總長度與區塊長度都是 DWORD。先驗證客體範圍，再複製來源。
                require(arg(1)<=UINT32_MAX && arg(5)<=UINT32_MAX-44);
                memory.check(GuestAddress{arg(0)},arg(1),Access::Read);
                if(arg(5))memory.check(GuestAddress{arg(4)},arg(5),Access::Read);
                const auto source=read_bytes(memory,arg(0),static_cast<std::size_t>(arg(1)));
                std::vector<std::uint8_t> data;
                if(arg(5))data=read_bytes(memory,arg(4),static_cast<std::size_t>(arg(5)));
                constexpr std::uint32_t priv=0x56495250U;
                try{
                    const auto updated=graphics_dxbc_filter(source,[](auto tag){return tag!=priv;},priv,data);
                    write_pointer(arg(6),blob(updated));
                }catch(const std::invalid_argument&){result=0x80004005U;}
            }
            else if(symbol=="D3DGetBlobPart"){
                // (Data, Size, D3D_BLOB_PART, Flags, ppPart)：簽章部分回傳只含簽章的 DXBC 容器；其他部分回傳對應區塊的原始資料；不存在回 E_FAIL。
                output(4);write_pointer(arg(4),0);require(arg(0) && arg(1)>=32 && arg(1)<=16U*1024U*1024U && !u32(3));
                const auto bytes=read_bytes(memory,arg(0),static_cast<std::size_t>(arg(1)));const auto part=u32(2);
                constexpr std::array<std::uint32_t,5> signature_masks{1,2,3,4,7};
                // DEBUG_INFO 5 SDBG、LEGACY_SHADER 6 Aon9、XNA_PREPASS 7 XNAP、XNA 8 XNAS、PDB 9 SPDB、PRIVATE_DATA 10 PRIV、ROOT_SIGNATURE 11 RTS0、DEBUG_NAME 12 ILDN。
                constexpr std::array<std::uint32_t,8> tags{0x47424453U,0x396e6f41U,0x50414e58U,0x53414e58U,0x42445053U,0x56495250U,0x30535452U,0x4e444c49U};
                if(part<signature_masks.size()){try{write_pointer(arg(4),blob(graphics_signature_blob(bytes,signature_masks[part])));}catch(const std::invalid_argument&){result=0x80004005U;}}
                else if(part>=5 && part<5+tags.size()){const auto data=graphics_dxbc_section(bytes,tags[part-5]);if(!data)result=0x80004005U;else write_pointer(arg(4),blob(*data));}
                else result=0x80070057U;
            }
            else if(symbol=="D3DStripShader"){
                if(!arg(3))result=0x80004005U;
                else if(!arg(0) || arg(1)<32)result=0x8876086cU;
                else{
                    output(3);
                    memory.check(GuestAddress{arg(0)},arg(1),Access::Read);
                    // 44 起可移除私有資料，47 起可移除根簽章。其他區塊依原序重新封裝。
                    const auto supported=service.family=="d3dcompiler_47.dll"?0x1fU:service.family=="d3dcompiler_46.dll"?0x0fU:0x07U;
                    const auto flags=u32(2)&supported;
                    try{
                        const auto stripped=graphics_dxbc_filter(read_bytes(memory,arg(0),static_cast<std::size_t>(arg(1))),[flags](std::uint32_t tag){
                            if((flags&1U) && (tag==0x46454452U || tag==0x54415453U))return false;
                            if((flags&2U) && (tag==0x47424453U || tag==0x42445053U || tag==0x42444c49U || tag==0x4e444c49U))return false;
                            if((flags&8U) && tag==0x56495250U)return false;
                            if((flags&16U) && tag==0x30535452U)return false;
                            return true;
                        });
                        write_pointer(arg(3),blob(stripped));
                    }catch(const std::invalid_argument&){result=0x80004005U;}
                }
            }
            else if(symbol=="D3DReadFileToBlob"){
                // (FileName（寬字元）, ppContents)
                output(1);write_pointer(arg(1),0);require(arg(0));
                const auto path=utf16_to_utf8(normalized_windows_path(read_utf16(memory,GuestAddress{arg(0)}),runtime_.current_directory));
                const auto opened=filesystem_.writable()?filesystem_.open_host(path,0x80000000U,3,0x80,1):
                    filesystem_.open_reader(path,{},{},1);
                if(opened.error)result=0x80070000U|opened.error;
                else{const auto info=opened.file->information();if(info.error)result=0x80070000U|info.error;
                    else{require(info.metadata.size<=256U*1024U*1024U);std::vector<std::uint8_t> data(static_cast<std::size_t>(info.metadata.size));const auto io=opened.file->read(data,0);
                        if(io.error || io.bytes!=data.size())result=0x80070000U|(io.error?io.error:38U);else write_pointer(arg(1),blob(data));}}
            }
            else {
                // 遊戲已載入自帶的 HLSL 編譯器（app-local d3dcompiler，見 load_module）：D3DX11CompileFromMemory 直接尾呼叫它的 D3DCompile。
                // 兩者參數相同，只差 pPump／pHResult（同步編譯時皆為 NULL）：ppShader、ppErrorMsgs 移到 D3DCompile 的第 10、11 個參數位置，
                // 回傳值就是 D3DCompile 的 HRESULT。x86 為 stdcall：D3DX 多兩個參數（8 位元組），返回位址與參數整體上移 8 位元組，讓被呼叫端的出棧量相符。
                if(symbol=="D3DX11CompileFromMemory" && !effect_compile && !arg(9) && !arg(12)){
                    std::uint64_t compile=0;
                    for(const std::u16string_view name:{std::u16string_view{u"d3dcompiler_47.dll"},std::u16string_view{u"d3dcompiler_46.dll"},std::u16string_view{u"d3dcompiler_43.dll"}}){
                        const auto base=find_module(name);
                        if(!base || runtime_.builtin_images.contains(base))continue;
                        std::vector<std::uint64_t> created;
                        try{compile=module_export(memory,base,"D3DCompile",std::nullopt,created,0,&state);}catch(const std::exception&){compile=0;}
                        if(compile && created.empty())break;
                        compile=0;
                    }
                    if(compile){
                        const auto unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);const auto sp=state.reg(Gpr::Rsp);
                        const auto shader=arg(10),errors=arg(11);
                        if(!x86_){
                            memory.store(GuestAddress{sp+8+8*9},64,shader);memory.store(GuestAddress{sp+8+8*10},64,errors);
                        }else{
                            std::array<std::uint64_t,9> values{};for(unsigned i=0;i<9;++i)values[i]=arg(i);
                            const auto ret=memory.load(GuestAddress{sp},32);const auto moved=sp+8;
                            memory.store(GuestAddress{moved+4+4*10},32,errors);memory.store(GuestAddress{moved+4+4*9},32,shader);
                            for(unsigned i=9;i-->0;)memory.store(GuestAddress{moved+4+4*i},32,values[i]);
                            memory.store(GuestAddress{moved},32,ret);state.reg(Gpr::Rsp)=moved;
                        }
                        (void)bits;state.rip=GuestAddress{compile};state.rep_compare={};return std::nullopt;
                    }
                }
                const D3dxShaderEntry d3dx_entry(symbol);
                const bool d3dx=d3dx_entry.valid && !d3dx_entry.preprocess;
                const bool file=symbol.find("FromFile")!=symbol.npos,resource=symbol.find("FromResource")!=symbol.npos;
                const bool compile_file=symbol=="D3DCompileFromFile",preprocess=symbol=="D3DPreprocess" || d3dx_entry.preprocess,assemble=symbol=="D3DAssemble";
                // D3D10CompileShader 與 D3DCompile 相同但沒有 Flags2；D3D10CompileEffectFromMemory 以 fx_4_0 編譯，HLSL／FX 旗標在第 6、7 個參數。
                const bool d3d10_shader=symbol=="D3D10CompileShader",d3d10_effect=symbol=="D3D10CompileEffectFromMemory";
                const unsigned macros_arg=file?1:3,include_arg=file?2:4,entry_arg=file?3:5,profile_arg=file?4:6,flags_arg=file?5:(d3d10_effect || assemble?5:7);
                const unsigned code=d3dx_entry.valid?d3dx_entry.code_arg:compile_file?7:preprocess?5:assemble?6:d3d10_shader?8:d3d10_effect?7:(symbol=="D3DCompile2"?12:9),errors=code+1;
                if(!assemble || arg(code)){output(code);write_pointer(arg(code),0);}
                if(arg(errors)){output(errors);write_pointer(arg(errors),0);}
                // 同步編譯共用 HLSL 後端；自訂 include 經原執行緒的真正客體 callback。
                if(d3dx_entry.valid){
                    require(!arg(d3dx_entry.pump_arg));
                    const auto status=d3dx_entry.has_status?arg(code+2):0;
                    if(status)memory.check(GuestAddress{status},4,Access::Write);
                    compile_status=status;
                }else if(compile_file)require(!(u32(6)&~3U) && (!u32(6) || read_ansi(memory,arg(profile_arg)).starts_with("fx_")));
                else if(!d3d10_shader && !d3d10_effect && !preprocess && !assemble)require(!(u32(8)&~3U) && (!u32(8) || read_ansi(memory,arg(profile_arg)).starts_with("fx_")));
                if(symbol=="D3DCompile2")require(!u32(9) && !arg(10) && !arg(11));
                std::string source_name="shader";
                std::vector<std::uint8_t> source;
                if(file){
                    source_name=symbol.ends_with('W') || compile_file?utf16_to_utf8(read_utf16(memory,GuestAddress{arg(0)})):ansi_to_utf8(read_ansi(memory,arg(0)));
                    const auto opened=filesystem_.open_reader(source_name);
                    if(opened.error)throw texture_image::Error(0x80070000U|opened.error,"無法讀取 shader 檔案");
                    const auto info=opened.file->information();
                    if(info.error)throw texture_image::Error(0x80070000U|info.error,"無法取得 shader 檔案大小");
                    require(info.metadata.size>0 && info.metadata.size<=16*1024*1024);
                    source.resize(static_cast<std::size_t>(info.metadata.size));const auto io=opened.file->read(source,0);
                    if(io.error || io.bytes!=source.size())throw texture_image::Error(0x80070000U|(io.error?io.error:38U),"shader 檔案讀取未完成");
                }else if(resource){
                    const auto found=gui_resource(memory,arg(0),arg(1),10,symbol.ends_with('W'));
                    if(!found)throw texture_image::Error(0x80070716U,"找不到 shader RCDATA 資源");
                    const auto size=memory.load(GuestAddress{found+4},32);require(size>0 && size<=16*1024*1024);
                    source=read_bytes(memory,resource_image(found,true)->base+memory.load(GuestAddress{found},32),size);
                    if(arg(2))source_name=symbol.ends_with('W')?utf16_to_utf8(read_utf16(memory,GuestAddress{arg(2)})):ansi_to_utf8(read_ansi(memory,arg(2)));
                }else{
                    require(arg(1)>0 && arg(1)<=16*1024*1024);source=read_bytes(memory,arg(0),static_cast<std::size_t>(arg(1)));
                    if(arg(2))source_name=read_ansi(memory,arg(2));
                }
                const auto magic=source.size()>=4?word(source,0):0;
                if(effect_compile && (magic==0x43425844 || magic==0xfeff1001 || magic==0xfeff1011)){
                    write_pointer(arg(code),blob(source));
                }else{
                std::vector<std::pair<std::string,std::string>> macros;
                if(arg(macros_arg))for(unsigned i=0;i<256;++i){const auto at=arg(macros_arg)+i*2*pointer_size,name=memory.load(GuestAddress{at},pointer_bits);if(!name)break;const auto value=memory.load(GuestAddress{at+pointer_size},pointer_bits);macros.emplace_back(read_ansi(memory,name),value?read_ansi(memory,value):"");require(i<255);}
                D3DCompileOperation* operation=nullptr;
                if(arg(include_arg)>1){
                    for(auto& [key,job]:bridge.compilations){(void)key;if(job.thread==threads_.current && job.stack==state.reg(Gpr::Rsp) && job.service.symbol==service.symbol){operation=&job;break;}}
                    if(!operation){
                        require(bridge.compilations.size()<128);
                        D3DCompileOperation job;job.id=++bridge.next_compilation;job.thread=threads_.current;job.stack=state.reg(Gpr::Rsp);
                        job.handler=arg(include_arg);job.service=service;job.source=source;
                        operation=&bridge.compilations.emplace(job.id,std::move(job)).first->second;
                    }else source=operation->source;
                }
                HlslIncludeLoader include_loader;
                std::size_t include_cursor=0;
                if(operation)include_loader=[&](std::string_view filename,bool local,std::string_view parent)->std::optional<HlslIncludeSource>{
                    if(operation->pending)return std::nullopt;
                    if(include_cursor<operation->includes.size()){
                        const auto& entry=operation->includes[include_cursor++];
                        require(entry.filename==filename && entry.local==local && entry.parent==parent);
                        if(entry.success)return HlslIncludeSource{entry.name,entry.bytes};return std::nullopt;
                    }
                    if(operation->includes.size()>=256)return std::nullopt;
                    D3DCompileInclude entry;entry.filename=filename;entry.local=local;entry.parent=parent;
                    entry.name="include#"+std::to_string(include_cursor)+":"+std::string(filename);
                    operation->pending=std::move(entry);return std::nullopt;
                };

                // D3DX 的檔案入口提供預設 include；D3DCompile 記憶體入口須明確傳入 STANDARD_FILE_INCLUDE。
                if(!operation && ((file && !compile_file) || arg(include_arg)==1))include_loader=[&](std::string_view filename,bool local,std::string_view parent)->std::optional<HlslIncludeSource>{
                    const auto directory=[](std::string_view path){const auto at=path.find_last_of("/\\");return at==path.npos?std::string{}:std::string(path.substr(0,at+1));};
                    const bool absolute=filename.starts_with('/') || filename.starts_with('\\') || (filename.size()>1 && filename[1]==':');
                    std::vector<std::string> paths;if(absolute)paths.emplace_back(filename);else{
                        if(local)paths.push_back(directory(parent)+std::string(filename));
                        paths.push_back(directory(source_name)+std::string(filename));paths.emplace_back(filename);
                    }
                    std::set<std::string> seen;
                    for(const auto& path:paths){
                        if(!seen.insert(path).second)continue;const auto opened=filesystem_.open_reader(path);if(opened.error)continue;
                        const auto info=opened.file->information();if(info.error || info.metadata.size>16U*1024U*1024U)continue;
                        HlslIncludeSource included{path,std::vector<std::uint8_t>(static_cast<std::size_t>(info.metadata.size))};const auto io=opened.file->read(included.bytes,0);
                        if(!io.error && io.bytes==included.bytes.size())return included;
                    }
                    return std::nullopt;
                };
                bool assembly_started=operation && operation->assembly_started;
                auto compilation=operation && operation->result?*operation->result:
                    preprocess?graphics_preprocess_shader(source,source_name,macros,include_loader):
                    assemble?graphics_assemble_shader(source,source_name,macros,u32(flags_arg),include_loader,&assembly_started):
                    // lib_* 目標：著色器函式庫（D3DLoadModule／ID3D11Linker 使用），見 hlsl_library.cpp。
                    !d3d10_effect && hlsl_library::is_library_profile(read_ansi(memory,arg(profile_arg)))?
                        hlsl_library::compile_library(source,source_name,read_ansi(memory,arg(profile_arg)),macros,u32(flags_arg),include_loader):
                    graphics_compile_hlsl_includes(source,source_name,!d3d10_effect && arg(entry_arg)?read_ansi(memory,arg(entry_arg)):"main",d3d10_effect?std::string("fx_4_0"):read_ansi(memory,arg(profile_arg)),macros,u32(flags_arg),include_loader,d3dx?u32(file?6:8):compile_file?u32(6):d3d10_shader?0U:d3d10_effect?u32(6):u32(8));
                if(preprocess && !compilation.bytecode.empty() && compilation.bytecode.back()!=0 && (!operation || !operation->pending))compilation.bytecode.push_back(0); // 前處理文字以 NUL 結尾
                if(operation){
                    if(operation->pending){
                        const auto& entry=*operation->pending;
                        operation->scratch=allocate_heap(memory,pointer_size+4+entry.filename.size()+1);if(!operation->scratch)throw std::bad_alloc{};
                        memory.fill(GuestAddress{operation->scratch},0,pointer_size+4+entry.filename.size()+1);
                        const auto filename=operation->scratch+pointer_size+4;
                        memory.write(GuestAddress{filename},std::span(reinterpret_cast<const std::uint8_t*>(entry.filename.data()),entry.filename.size()));
                        auto parent=operation->root_data;
                        for(const auto& opened:operation->includes)if(opened.name==entry.parent){parent=opened.data;break;}
                        const auto table=memory.load(GuestAddress{operation->handler},pointer_bits);
                        const auto callback=memory.load(GuestAddress{table},pointer_bits);
                        start_callbacks(state,memory,{{callback,{operation->handler,entry.local?0U:1U,filename,parent,operation->scratch,operation->scratch+pointer_size}}},Continuation::D3DCompileOperation,operation->id);
                        return std::nullopt;
                    }
                    operation->assembly_started=assembly_started;
                    operation->result=compilation;
                    if(!operation->closed){
                        std::vector<GuestCallback> callbacks;
                        const auto table=memory.load(GuestAddress{operation->handler},pointer_bits);
                        const auto callback=memory.load(GuestAddress{table+pointer_size},pointer_bits);
                        for(auto it=operation->includes.rbegin();it!=operation->includes.rend();++it)if(it->success)callbacks.push_back({callback,{operation->handler,it->data}});
                        operation->closing=true;
                        start_callbacks(state,memory,std::move(callbacks),Continuation::D3DCompileOperation,operation->id);
                        return std::nullopt;
                    }
                    bridge.compilations.erase(operation->id);operation=nullptr;
                }
                if(compilation.bytecode.empty() && std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS"))std::fprintf(stderr,"[hlsl] %s: %s\n",source_name.c_str(),compilation.messages.c_str());
                if(!compilation.messages.empty() && arg(errors)){std::vector<std::uint8_t> message(compilation.messages.begin(),compilation.messages.end());message.push_back(0);write_pointer(arg(errors),blob(message));}
                if(compilation.bytecode.empty())result=assembly_started?0x88760b59U:failure;
                else if(arg(code))write_pointer(arg(code),blob(compilation.bytecode));
                }
            }
        }
