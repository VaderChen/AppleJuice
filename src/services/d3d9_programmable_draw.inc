                        require(type>=1 && type<=6 && primitives<=349525 && (!up || stride>0));
                        const std::uint32_t count=type==1?primitives:type==2?primitives*2:type==3?primitives+1:type==4?primitives*3:primitives+2;
                        if(count){
                            // 每裝置重用同一份描述，結束時（含例外）只重設用到的欄位；X64ARM_D3D9_DRAW_REUSE=0 每次新建。
                            static const bool draw_reuse=[] {const auto* value=std::getenv("X64ARM_D3D9_DRAW_REUSE");return !value || std::string_view(value)!="0";}();
                            std::shared_ptr<GraphicsDraw> draw_holder;
                            static const bool draw_pool=[] {const auto* value=std::getenv("X64ARM_D3D9_DRAW_POOL");return !value || std::string_view(value)!="0";}();
                            bool pooled=false;
                            if(draw_reuse && draw_pool){
                                // 由游標起找一份後端已放開的描述（use_count 為 1 表示只剩池持有）；找不到且池未滿就新增，池滿則退回單一描述＋複製。
                                constexpr std::size_t pool_limit=256;auto& pool=object.draw_pool;
                                std::size_t pool_index=0;object.draw_pool_clean.resize(pool.size());
                                for(std::size_t tries=0;tries<4 && tries<pool.size();++tries){const auto at=(object.draw_pool_cursor+tries)%pool.size();auto& slot=pool[at];
                                    if(slot.use_count()==1){draw_holder=slot;pool_index=at;object.draw_pool_cursor=(at+1)%pool.size();break;}}
                                if(!draw_holder && pool.size()<pool_limit){pool.push_back(std::make_shared<GraphicsDraw>());object.draw_pool_clean.push_back(0);draw_holder=pool.back();pool_index=pool.size()-1;object.draw_pool_cursor=0;}
                                // 呈現時已重設、之後沒再用過的描述不必再重設（見 draw_pool_clean）。
                                if(draw_holder){pooled=true;if(!object.draw_pool_clean[pool_index])reset_d3d9_draw(*draw_holder);object.draw_pool_clean[pool_index]=0;}
                            }
                            if(!draw_holder){if(draw_reuse){if(!object.draw_reuse)object.draw_reuse=std::make_shared<GraphicsDraw>();draw_holder=object.draw_reuse;}
                                else draw_holder=std::make_shared<GraphicsDraw>();}
                            GraphicsDraw& draw=*draw_holder;
                            struct DrawReset {GraphicsDraw& draw;bool active;~DrawReset(){if(active)reset_d3d9_draw(draw);}} draw_reset{draw,draw_reuse && !pooled};
                            // 診斷：X64ARM_TRACE_D3D9_DRAW_PROFILE=1 每 20000 次繪製列出各階段平均耗時（配置、緩衝、常數、貼圖、狀態、後端）。
                            static const bool draw_profile=std::getenv("X64ARM_TRACE_D3D9_DRAW_PROFILE")!=nullptr;
                            static std::array<std::atomic<std::uint64_t>,7> profile_ns{};static std::atomic<std::uint64_t> profile_draws{};
                            auto profile_last=draw_profile?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
                            const auto profile_mark=[&](unsigned phase){if(!draw_profile)return;const auto now=std::chrono::steady_clock::now();d3d9_profile_frame_draw_ns+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now-profile_last).count());profile_ns[phase]+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now-profile_last).count());profile_last=now;};
                            const bool fixed_vertex=!object.shaders[0];draw.topology=type==1?1:type==2?2:type==3?3:type==4?4:5;draw.count=count;
                            std::vector<std::uint8_t> fvf_storage;std::shared_ptr<Object> decl_owner;if(object.vertex_declaration)decl_owner=get(object.vertex_declaration,Kind::VertexDeclaration);else fvf_storage=fvf_decl(object.fvf);const std::vector<std::uint8_t>& decl=decl_owner?decl_owner->pixels:fvf_storage;
                            const bool fixed_rhw=[&](){for(std::size_t i=0;i+8<decl.size();i+=8)if(decl[i+6]==9 && decl[i+7]==0)return true;return false;}();
                            constexpr std::array<const char*,14> usages{"POSITION","BLENDWEIGHT","BLENDINDICES","NORMAL","PSIZE","TEXCOORD","TANGENT","BINORMAL","TESSFACTOR","POSITIONT","COLOR","FOG","DEPTH","SAMPLE"};
                            constexpr std::array<unsigned,17> formats{41,16,6,2,87,30,38,14,28,37,13,35,11,25,24,34,10};
                            if(!up && (object.stream_frequency[0]&0x40000000U)){require(indexed && !fixed_vertex);draw.instances=object.stream_frequency[0]&0x3fffffffU;}
                            for(std::size_t i=0;i+8<decl.size();i+=8){require(decl[i]<16 && !decl[i+1] && decl[i+4]<formats.size() && !decl[i+5] && decl[i+6]<usages.size());require(decl[i+4]!=13 && decl[i+4]!=14,unavailable);require(!up || decl[i]==0);const auto frequency=up?1U:object.stream_frequency[decl[i]];const bool instance=(frequency&0x80000000U)!=0;require(!instance || (indexed && (object.stream_frequency[0]&0x40000000U)));draw.layout.push_back({fixed_vertex && decl[i+6]==9?"POSITION":usages[decl[i+6]],decl[i+7],formats[decl[i+4]],decl[i],unsigned(decl[i+2])|(unsigned(decl[i+3])<<8),instance?1U:0U,instance?(frequency&0x3fffffffU):0U});}
                            profile_mark(0);
                            const auto buffer=[&](std::span<const std::uint8_t> bytes,unsigned bind,Object* owner=nullptr){GraphicsResourceDesc d;require(!bytes.empty() && bytes.size()<=UINT32_MAX);if(resource_cache && owner && owner->cached_resource && owner->cached_pixels.size()==1 && std::equal(bytes.begin(),bytes.end(),owner->cached_pixels[0].begin(),owner->cached_pixels[0].end()))return owner->cached_resource;d.width=static_cast<std::uint32_t>(bytes.size());d.bind=bind;d.initialized=d.width;auto resource=object.native->graphics_resource(d);object.native->graphics_write(GraphicsView{resource},bytes,0,0);if(resource_cache && owner){std::vector<std::vector<std::uint8_t>> snapshots;snapshots.emplace_back(bytes.begin(),bytes.end());owner->cached_pixels=std::move(snapshots);owner->cached_resource=resource;}return resource;};
                            // 裝置建立的頂點／索引緩衝：內容世代未變就沿用 GPU 緩衝；只有 NOOVERWRITE 的更新直接寫入原緩衝的範圍，其餘改建新緩衝。
                            const auto buffer_object=[&](Object& owner,unsigned bind)->std::shared_ptr<GraphicsResource>{
                                if(!owner.shadow_buffer || !resource_cache)return buffer(owner.pixels,bind,&owner);
                                if(owner.cached_resource && owner.cached_generation==owner.content_generation)return owner.cached_resource;
                                if(owner.cached_resource && !owner.upload_rename && owner.upload_begin<owner.upload_end && owner.cached_resource->desc.width==owner.pixels.size()){
                                    GraphicsView view{owner.cached_resource};view.first=owner.upload_begin;
                                    object.native->graphics_write_unused(view,std::span<const std::uint8_t>(owner.pixels).subspan(owner.upload_begin,owner.upload_end-owner.upload_begin));
                                }else if(d3d9_discard_rename() && owner.cached_resource && owner.cached_resource->desc.width==owner.pixels.size()){
                                    // 改名（DISCARD 或一般鎖定）沿用 D3D11 Map(DISCARD) 的後端機制：內容相同略過、GPU 沒在用就地寫入、在用則換上池中
                                    // 同長度的 backing（已編碼的繪製保有舊 backing），資源身分不變，不再每次新建 Metal 緩衝並整份清零。
                                    object.native->graphics_write_discard(GraphicsView{owner.cached_resource},owner.pixels,0,0);
                                }else{
                                    require(!owner.pixels.empty() && owner.pixels.size()<=UINT32_MAX);GraphicsResourceDesc d;d.width=static_cast<std::uint32_t>(owner.pixels.size());d.bind=bind;d.initialized=d.width;
                                    auto resource=object.native->graphics_resource(d);object.native->graphics_write(GraphicsView{resource},owner.pixels,0,0);owner.cached_resource=std::move(resource);
                                }
                                owner.cached_pixels.clear();owner.cached_generation=owner.content_generation;owner.upload_begin=UINT32_MAX;owner.upload_end=0;owner.upload_rename=false;return owner.cached_resource;
                            };
                            if(up){const auto vertices=indexed?u(2)+u(3):count;draw.vertices[0]={buffer(read(arg(indexed?7:3),std::uint64_t{vertices}*stride),1),stride,0};}
                            else{draw.start=indexed?u(5):u(2);draw.base_vertex=indexed?static_cast<std::int32_t>(u(2)):0;}
                            if(indexed){const auto format=up?u(6):get(object.index_buffer,Kind::IndexBuffer)->format;require(format==101 || format==102);draw.indexed=true;draw.index_format=format==101?57:42;
                                if(up)draw.indices=buffer(read(arg(5),std::uint64_t{count}*(format==101?2:4)),2);else{auto ib=get(object.index_buffer,Kind::IndexBuffer);require(!ib->mapped);draw.indices=buffer_object(*ib,2);}}
                            if(!up){
                                std::uint64_t vertex_count=std::uint64_t{draw.start}+count;
                                if(indexed){auto ib=get(object.index_buffer,Kind::IndexBuffer);const unsigned size=draw.index_format==57?2:4;require((std::uint64_t{draw.start}+count)*size<=ib->pixels.size());vertex_count=0;
                                    const auto range=graphics_index_range(std::span<const std::uint8_t>(ib->pixels).subspan(std::size_t(draw.start)*size,std::size_t(count)*size),size);require(std::int64_t{draw.base_vertex}+range.minimum>=0);vertex_count=static_cast<std::uint64_t>(std::int64_t{draw.base_vertex}+range.maximum)+1;}
                                for(unsigned slot=0;slot<16;++slot){unsigned extent=0;bool instance=false;for(const auto& e:draw.layout)if(e.slot==slot){extent=std::max(extent,e.offset+graphics_format_bytes(e.format));instance=e.classification!=0;}if(!extent)continue;
                                    const auto stream=slot?object.extra_streams[slot-1]:D3DStream{object.vertex_buffer,object.stream_offset,object.stream_stride};auto vb=get(stream.buffer,Kind::VertexBuffer);require(!vb->mapped);
                                    const auto frequency=object.stream_frequency[slot];const unsigned divider=(frequency&0xc0000000U)?1U:frequency;require(divider==1 || !indexed);
                                    const auto needed=instance?(std::uint64_t{draw.instances}-1)/(frequency&0x3fffffffU)+1:vertex_count;
                                    require(needed && stream.offset<vb->pixels.size() && extent<=vb->pixels.size()-stream.offset && (!stream.stride || ((needed-1)/divider)*stream.stride<=vb->pixels.size()-stream.offset-extent));
                                    if(!stream.stride || divider>1){require(needed<=UINT32_MAX/extent);std::vector<std::uint8_t> expanded(static_cast<std::size_t>(needed)*extent);for(std::uint64_t i=0;i<needed;++i)std::copy_n(vb->pixels.data()+stream.offset+(stream.stride?(i/divider)*stream.stride:0),extent,expanded.data()+i*extent);draw.vertices[slot]={buffer(expanded,1),extent,0};}
                                    else draw.vertices[slot]={buffer_object(*vb,1),stream.stride,stream.offset};
                                }
                            }
                            if(type==6){std::vector<std::uint32_t> fan(count);if(indexed){const auto data=object.native->graphics_read(GraphicsView{draw.indices});const unsigned size=draw.index_format==57?2:4;require(std::uint64_t{draw.start+count}*size<=data.size());for(unsigned i=0;i<count;++i)std::memcpy(&fan[i],data.data()+std::size_t(draw.start+i)*size,size);}else for(unsigned i=0;i<count;++i)fan[i]=draw.start+i;
                                std::vector<std::uint32_t> triangles;triangles.reserve(std::size_t(primitives)*3);for(unsigned i=0;i<primitives;++i){triangles.push_back(fan[0]);triangles.push_back(fan[i+1]);triangles.push_back(fan[i+2]);}draw.indices=buffer(std::span(reinterpret_cast<const std::uint8_t*>(triangles.data()),triangles.size()*4),2);draw.indexed=true;draw.index_format=42;draw.start=0;draw.count=primitives*3;draw.topology=4;}
                            profile_mark(1);
                            std::vector<std::uint8_t> fixed_constants;
                            if(fixed_vertex){
                                const auto position=std::find_if(draw.layout.begin(),draw.layout.end(),[](const auto& element){return element.semantic=="POSITION";});require(position!=draw.layout.end() && (fixed_rhw || !object.render.at(137)),unavailable);
                                // 固定像素管線開霧時輸出 FOG：表格霧為視空間深度（已轉換頂點取 1/RHW），否則為頂點霧因子（RANGEFOGENABLE 用距離），
                                // 兩種模式皆 NONE 時取鏡面色 alpha；c16＝（FOGSTART、FOGEND、FOGDENSITY）。
                                const bool fixed_fog=object.render.at(28) && !object.shaders[1];const auto fog_table=object.render.at(35),fog_vertex=object.render.at(140);
                                std::string source="float4 viewport:register(c0);row_major float4x4 world:register(c4);row_major float4x4 view:register(c8);row_major float4x4 projection:register(c12);float4 fogp:register(c16);struct Input{";
                                for(unsigned i=0;i<draw.layout.size();++i){const auto& element=draw.layout[i];source+="float4 e"+std::to_string(i)+":"+element.semantic+std::to_string(element.index)+";";}
                                source+="};struct Output{float4 p:POSITION;float4 c:COLOR0;float4 s:COLOR1;";for(const auto& element:draw.layout)if(element.semantic=="TEXCOORD")source+="float4 t"+std::to_string(element.index)+":TEXCOORD"+std::to_string(element.index)+";";if(fixed_fog)source+="float f:FOG;";source+="};Output main(Input i){Output o;";
                                const auto p="i.e"+std::to_string(position-draw.layout.begin());source+=fixed_rhw?"o.p=float4("+p+".xy*viewport.xy+viewport.zw,"+p+".z,1)/"+p+".w;":"o.p=mul(mul(mul("+p+",world),view),projection);";
                                source+="o.c=float4(1,1,1,1);o.s=float4(0,0,0,0);";for(unsigned i=0;i<draw.layout.size();++i){const auto& element=draw.layout[i];if(element.semantic=="TEXCOORD")source+="o.t"+std::to_string(element.index)+"=i.e"+std::to_string(i)+";";else if(element.semantic=="COLOR" && element.index<2)source+=std::string(element.index?"o.s":"o.c")+"=i.e"+std::to_string(i)+";";}
                                if(fixed_fog){const bool specular_input=std::any_of(draw.layout.begin(),draw.layout.end(),[](const auto& element){return element.semantic=="COLOR" && element.index==1;});
                                    const std::string specular_alpha=specular_input?"o.f=o.s.a;":"o.f=1;";
                                    if(fixed_rhw)source+=fog_table?"o.f=1/"+p+".w;":specular_alpha;
                                    else{source+="float4 eye=mul(mul("+p+",world),view);";const std::string distance=object.render.at(48)?"length(eye.xyz)":"eye.z";
                                        if(fog_table)source+="o.f=eye.z;";else if(fog_vertex==3)source+="o.f=(fogp.y-"+distance+")/(fogp.y-fogp.x);";else if(fog_vertex==1)source+="o.f=exp(-fogp.z*"+distance+");";
                                        else if(fog_vertex==2)source+="{float d=fogp.z*"+distance+";o.f=exp(-d*d);}";else source+=specular_alpha;}}
                                source+="return o;}";
                                auto& shader=object.fixed_shaders[source];if(!shader){const auto compiled=graphics_compile_hlsl(std::span(reinterpret_cast<const std::uint8_t*>(source.data()),source.size()),"D3D9 fixed vertex stage","main","vs_2_0",{},0);if(compiled.bytecode.empty())throw std::invalid_argument("固定頂點管線編譯失敗："+compiled.messages);shader=object.native->graphics_shader(0,compiled.bytecode);}draw.stages.edit(0).shader=shader;
                                fixed_constants.resize(4096);const auto& v=object.viewport;const std::array<float,4> viewport{2.F/static_cast<float>(v[2]),-2.F/static_cast<float>(v[3]),-1.F+(1.F-2.F*static_cast<float>(v[0]))/static_cast<float>(v[2]),1.F-(1.F-2.F*static_cast<float>(v[1]))/static_cast<float>(v[3])};std::memcpy(fixed_constants.data(),viewport.data(),16);unsigned at=64;for(auto transform:{256U,2U,3U}){std::memcpy(fixed_constants.data()+at,object.transforms.at(transform).data(),64);at+=64;}
                                for(unsigned component=0;component<3;++component){const auto fog_parameter=object.render.at(36+component);std::memcpy(fixed_constants.data()+256+component*4,&fog_parameter,4);}
                            }
                            // 沒有像素著色器：依貼圖階段狀態產生固定像素管線（8 階段，見 d3d9_fixed_pixel.hpp），常數另以 c0～c24 傳入。
                            std::vector<std::uint8_t> fixed_pixel_constants;
                            if(!object.shaders[1]){
                                d3d9_fixed::PixelInputs inputs;inputs.fixed_vertex=fixed_vertex;inputs.specular_enable=object.render.at(29)!=0;
                                if(fixed_vertex){inputs.diffuse=inputs.specular=true;for(const auto& element:draw.layout)if(element.semantic=="TEXCOORD" && element.index<8)inputs.texcoord[element.index]=true;
                                    if(object.render.at(28)){inputs.fog=object.render.at(35)?2U:1U;inputs.table_mode=object.render.at(35);}}
                                else{auto vertex=get(object.shaders[0],Kind::VertexShader);if(!vertex->legacy_outputs_ready){vertex->legacy_outputs=graphics_legacy_semantics(vertex->pixels,true);vertex->legacy_outputs_ready=true;}
                                    for(const auto& [usage,index]:vertex->legacy_outputs){if(usage==10 && index<2)(index?inputs.specular:inputs.diffuse)=true;else if(usage==5 && index<8)inputs.texcoord[index]=true;
                                        // 頂點著色器搭配固定像素管線：FOGTABLEMODE 為 NONE 時霧因子取 oFog（表格霧需要逐像素深度，尚未接入）。
                                        else if(usage==11 && index==0 && object.render.at(28) && !object.render.at(35))inputs.fog=1;}}
                                for(unsigned texture_stage=0;texture_stage<d3d9_fixed::stage_count;++texture_stage){const auto binding=texture_stage?object.extra_textures[texture_stage-1]:object.texture;if(!binding)continue;
                                    const auto texture_kind=get_texture(binding)->kind;inputs.texture[texture_stage]=texture_kind==Kind::CubeTexture?2U:texture_kind==Kind::VolumeTexture?3U:1U;}
                                auto& shader=object.fixed_pixel_shaders[d3d9_fixed::pixel_key(object.stage,inputs)];if(!shader){const auto source=d3d9_fixed::pixel_source(object.stage,inputs);const auto compiled=graphics_compile_hlsl(std::span(reinterpret_cast<const std::uint8_t*>(source.data()),source.size()),"D3D9 fixed pixel stage","main",d3d9_fixed::pixel_profile(inputs),{},0);if(compiled.bytecode.empty())throw std::invalid_argument("固定像素管線編譯失敗："+compiled.messages);shader=object.native->graphics_shader(1,compiled.bytecode);}draw.stages.edit(1).shader=shader;
                                fixed_pixel_constants=d3d9_fixed::pixel_constants(object.stage,object.render.at(60),object.render.at(34),object.render.at(36),object.render.at(37),object.render.at(38));
                            }
                            // 像素取樣器綁定陰影深度紋理（D16／D24X8／D24S8）時，該取樣器以比較取樣編譯（依遮罩快取在 PS 物件上），取樣器設 LESS_EQUAL。
                            std::uint32_t shadow_mask=0;if(object.shaders[1])for(unsigned slot=0;slot<16;++slot){const auto binding=slot?object.extra_textures[slot-1]:object.texture;if(binding && d9_shadow_depth(get_texture(binding)->format))shadow_mask|=1U<<slot;}
                            for(unsigned stage=0;stage<2;++stage){if(object.shaders[stage])draw.stages.edit(stage).shader=get(object.shaders[stage],stage?Kind::PixelShader:Kind::VertexShader)->shader;
                                if(stage==1 && shadow_mask){auto pixel=get(object.shaders[1],Kind::PixelShader);auto& variant=pixel->fixed_shaders["shadow:"+std::to_string(shadow_mask)];if(!variant)variant=object.native->graphics_legacy_shader_variant(1,pixel->pixels,shadow_mask);draw.stages.edit(1).shader=variant;}
                                for(unsigned register_set=0;register_set<3;++register_set){
                                    static const bool reuse_constants=[] {const auto* v=std::getenv("X64ARM_D3D9_CONSTANT_REUSE");return !v || std::string_view(v)!="0";}();
                                    if(reuse_constants){
                                        // 讀進每裝置重用的暫存區再與上次內容比對：不再每次繪製為六組常數各配置、清零一份緩衝。
                                        auto& values=object.constant_scratch[stage][register_set];auto& cached=object.constant_resources[stage][register_set];auto& last=object.constant_values[stage][register_set];
                                        // 該組自上次繪製後沒有寫入（客體常式與宿主寫入都會設旗標）：沿用上次的緩衝，不讀不比。X64ARM_D3D9_CONSTANT_DIRTY=0 每次重讀。
                                        static const bool dirty_flags=[] {const auto* v=std::getenv("X64ARM_D3D9_CONSTANT_DIRTY");return !v || std::string_view(v)!="0";}();
                                        if(!object.constants.take_dirty(stage,register_set) && dirty_flags && cached && !last.empty()){draw.stages.edit(stage).constants[register_set]=cached;continue;}
                                        if(register_set==2){std::array<std::uint8_t,64> raw;object.constants.read_into(stage,2,0,raw);values.assign(256,0);for(unsigned i=0;i<16;++i)std::copy_n(raw.data()+i*4,4,values.data()+i*16);}
                                        else{values.resize(d9_constant_limit(stage,register_set)*d9_constant_stride(register_set));object.constants.read_into(stage,register_set,0,values);}
                                        if(!cached || last!=values){if(d3d9_discard_rename() && cached && cached->desc.width==values.size())object.native->graphics_write_discard(GraphicsView{cached},values,0,0);else cached=buffer(values,4);last=values;}
                                        draw.stages.edit(stage).constants[register_set]=cached;continue;
                                    }
                                    auto values=object.constants.read(stage,register_set);if(register_set==2){std::vector<std::uint8_t> padded(256);for(unsigned i=0;i<16;++i)std::copy_n(values.data()+i*4,4,padded.data()+i*16);values=std::move(padded);}
                                    // 常數內容與上次繪製相同就沿用同一個不可變緩衝（X64ARM_D3D9_CONSTANT_REUSE=0 關閉作對照）。
                                    draw.stages.edit(stage).constants[register_set]=buffer(values,4);}}
                            {
                                static const bool reuse_fixed=[] {const auto* v=std::getenv("X64ARM_D3D9_CONSTANT_REUSE");return !v || std::string_view(v)!="0";}();
                                const auto fixed_buffer=[&](unsigned stage,std::vector<std::uint8_t>& values){
                                    if(!reuse_fixed)return buffer(values,4);
                                    auto& cached=object.fixed_constant_resources[stage];auto& last=object.fixed_constant_values[stage];
                                    if(!cached || last!=values){if(d3d9_discard_rename() && cached && cached->desc.width==values.size())object.native->graphics_write_discard(GraphicsView{cached},values,0,0);else cached=buffer(values,4);last=std::move(values);}
                                    return cached;};
                                if(fixed_vertex)draw.stages.edit(0).constants[0]=fixed_buffer(0,fixed_constants);
                                if(!fixed_pixel_constants.empty())draw.stages.edit(1).constants[0]=fixed_buffer(1,fixed_pixel_constants);
                            }
                            profile_mark(2);
                            // SM2+ 允許宣告省略 shader 輸入，其值未定義；使用共用零步幅串流。
                            // SM1 缺少輸入時須在 Draw 回傳前拒絕，不能等背景執行緒建立管線才發現。
                            if(!fixed_vertex){
                                const bool optional=((word(get(object.shaders[0],Kind::VertexShader)->pixels,0)>>8)&255)>=2;
                                for(const auto& input:draw.stages[0].shader->inputs){
                                    if(std::any_of(draw.layout.begin(),draw.layout.end(),[&](const auto& e){return e.semantic==input.semantic && e.index==input.index;}))continue;
                                    require(optional);
                                    if(!draw.vertices[31].resource){const std::array<std::uint8_t,16> zero{};draw.vertices[31]={buffer(zero,1,&object),0,0};}
                                    draw.layout.push_back({input.semantic,input.index,2,31,0,0,0});
                                }
                            }
                            for(unsigned slot=0;slot<20;++slot){const unsigned texture_stage=slot<16?1U:0U,texture_register=slot<16?slot:slot-16;const auto binding=slot?object.extra_textures[slot-1]:object.texture;if(!binding)continue;auto texture=get_texture(binding);const bool cube=texture->kind==Kind::CubeTexture,volume=texture->kind==Kind::VolumeTexture;GraphicsResourceDesc d;d.dimension=volume?4:3;d.depth=texture->depth;d.width=texture->width;d.height=texture->height;d.format=sampled_format(texture->format);d.bind=8;d.levels=texture->levels;d.layers=cube?6:1;d.misc=cube?4:0;auto native=texture_resource(object,*texture,object.sampler.at(slot*32+11)!=0);
                                draw.stages.edit(texture_stage).resources.edit(texture_register)={native,srgb_view_format(native->desc.format,object.sampler.at(slot*32+11)),texture->lod,texture->levels-texture->lod,0,d.layers};draw.stages.edit(texture_stage).resources.edit(texture_register).dimension=volume?8:cube?9:4;if(d9_raw_depth(texture->format))draw.stages.edit(texture_stage).resources.edit(texture_register).flags|=texture->format==0x5a544e49U?graphics_view_replicate_red:graphics_view_red_only;
                                {auto description=sampler_desc(object,slot,texture->lod,texture->levels,slot<16 && ((shadow_mask>>slot)&1U));auto& cached_sampler=object.sampler_cache[slot];
                                    // 描述與上次相同就沿用同一個取樣器物件，不再每張貼圖每次繪製查一次後端的取樣器表。
                                    if(!cached_sampler.second || cached_sampler.first!=description){cached_sampler.second=object.native->graphics_sampler(description);cached_sampler.first=std::move(description);}
                                    draw.stages.edit(texture_stage).samplers[texture_register]=cached_sampler.second;}}
                            profile_mark(3);
                            for(unsigned slot=0;slot<4;++slot)if(object.render_targets[slot]){draw.targets[slot]=get(object.render_targets[slot],Kind::Surface)->native_view;if(!slot)draw.targets[slot].format=srgb_view_format(draw.targets[slot].format,object.render.at(194));}require(draw.targets[0].resource!=nullptr,unavailable);if(object.depth_target)draw.depth=get(object.depth_target,Kind::Surface)->native_view;const auto& v=object.viewport;draw.viewports.push_back({static_cast<float>(v[0]),static_cast<float>(v[1]),static_cast<float>(v[2]),static_cast<float>(v[3]),fixed_vertex && fixed_rhw?0.F:real(v[4]),fixed_vertex && fixed_rhw?1.F:real(v[5])});draw.scissors.push_back(object.scissor);
                            // D3D9 的像素中心在整數座標；原生光柵器在半整數取樣。
                            // 平移 viewport 保留裁切前的客體位置及透視插值，不改寫遊戲 shader。
                            // POSITIONT 的生成頂點常式已含相同補償，不能再套一次。
                            if(!(fixed_vertex && fixed_rhw)){draw.viewports[0][0]+=0.5F;draw.viewports[0][1]+=0.5F;}
                            draw.depth_state.resize(52);put(draw.depth_state,0,object.render.at(7));put(draw.depth_state,4,object.render.at(14));put(draw.depth_state,8,object.render.at(23));
                            put(draw.depth_state,12,object.render.at(52));draw.depth_state[16]=object.render.at(58)&255;draw.depth_state[17]=object.render.at(59)&255;draw.stencil_reference=object.render.at(57)&255;for(unsigned face=0;face<2;++face){const bool ccw=face && type>=4 && object.render.at(185);const unsigned base=ccw?186:53;for(unsigned i=0;i<4;++i)put(draw.depth_state,20+face*16+i*4,object.render.at(base+i));}
                            draw.raster.resize(40);put(draw.raster,0,object.render.at(8)==2?2:3);put(draw.raster,4,object.render.at(22));put(draw.raster,8,0);put(draw.raster,24,1);put(draw.raster,28,object.render.at(174));
                            {const auto bias=real(object.render.at(195)),slope=real(object.render.at(175));if((bias!=0 && std::isfinite(bias)) || (slope!=0 && std::isfinite(slope))){
                                bool d16=false;if(object.depth_target)if(const auto found=bridge.objects.find(object.depth_target);found!=bridge.objects.end())d16=found->second->format==70 || found->second->format==80;
                                const auto units=std::isfinite(bias)?std::clamp(bias*(d16?65536.F:16777216.F),-2.0e9F,2.0e9F):0.F;
                                put(draw.raster,12,static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(units))));put(draw.raster,20,std::isfinite(slope)?object.render.at(175):0U);}}
                            draw.blend.resize(264);put(draw.blend,8,object.render.at(27));put(draw.blend,12,object.render.at(19));put(draw.blend,16,object.render.at(20));put(draw.blend,20,object.render.at(171));const bool separate_alpha=object.render.at(206)!=0;put(draw.blend,24,object.render.at(separate_alpha?207:19));put(draw.blend,28,object.render.at(separate_alpha?208:20));put(draw.blend,32,object.render.at(separate_alpha?209:171));draw.blend[36]=static_cast<std::uint8_t>(object.render.at(168));
                            // COLORWRITEENABLE1～3：其餘目標沿用同一混色設定、各自的寫入遮罩；BLENDFACTOR 為 D3DCOLOR（ARGB）。
                            if(object.render.at(190)!=object.render.at(168) || object.render.at(191)!=object.render.at(168) || object.render.at(192)!=object.render.at(168)){put(draw.blend,4,1);for(unsigned target=1;target<4;++target){std::copy_n(draw.blend.begin()+8,32,draw.blend.begin()+8+32*target);draw.blend[8+32*target+28]=static_cast<std::uint8_t>(object.render.at(189+target));}}
                            {const auto factor=object.render.at(193);draw.blend_factor={static_cast<float>((factor>>16)&255)/255.F,static_cast<float>((factor>>8)&255)/255.F,static_cast<float>(factor&255)/255.F,static_cast<float>(factor>>24)/255.F};}
                            static const bool capture_surfaces=std::getenv("X64ARM_D3D9_CAPTURE_SURFACES")!=nullptr;
                            if(capture_surfaces && !object.frames && v[2]==1 && v[3]==1){std::fprintf(stderr,"[d3d9 small target] root=%llu ps=%llu viewport=%u,%u,%u,%u scissor=%d cull=%u fixed=%d rhw=%d\n",static_cast<unsigned long long>(object.render_targets[0]),static_cast<unsigned long long>(object.shaders[1]),v[0],v[1],v[2],v[3],object.render.at(174),object.render.at(22),fixed_vertex,fixed_rhw);if(up){auto data=read(arg(indexed?7:3),std::uint64_t{count}*stride);for(unsigned at=0;at<data.size();at+=4)std::fprintf(stderr," %.8g",real(word(data,at)));std::fprintf(stderr,"\n");}}
                            if(capture_surfaces && !object.frames && !fixed_vertex)if(const auto* folder=std::getenv("X64ARM_D3D9_CAPTURE_DIR");folder && *folder){const auto capture_prefix=std::filesystem::path(folder)/("draw-"+std::to_string(object.draws));const auto dump=[&](const char* suffix,const auto& resource){if(resource){const auto data=object.native->graphics_read(GraphicsView{resource});std::ofstream out(capture_prefix.string()+suffix,std::ios::binary);out.write(reinterpret_cast<const char*>(data.data()),static_cast<std::streamsize>(data.size()));}};dump("-vertices.bin",draw.vertices[0].resource);dump("-constants.bin",draw.stages[0].constants[0]);dump("-indices.bin",draw.indices);std::ofstream out(capture_prefix.string()+"-layout.txt");out<<"stride="<<stride<<" start="<<draw.start<<" base="<<draw.base_vertex<<" count="<<draw.count<<" index_format="<<draw.index_format<<"\n";for(const auto& e:draw.layout)out<<e.semantic<<e.index<<" offset="<<e.offset<<" format="<<e.format<<"\n";}
                            if(object.render.at(15)){draw.alpha_function=object.render.at(25);draw.alpha_reference=object.render.at(24)&255;}
                            const auto visibility=visibility_slot(object);draw.visibility=visibility.buffer;draw.visibility_offset=visibility.offset;
                            // worker 呼叫：之後只剩 Metal 編碼與宿主端收尾，先放開映射共用鎖，協調者不必等命令緩衝節流。
                            if(auto& worker_release=detail::d3d9_worker_release();worker_release.guard && worker_release.guard->owns_lock() && !capture_surfaces){worker_release.guard->unlock();worker_release.released=true;}
                            profile_mark(4);
                            if(pooled)object.native->graphics_draw_shared(draw_holder);else object.native->graphics_draw(draw);++object.draws;
                            profile_mark(5);
                            if(draw_profile && (++profile_draws%20000)==0){std::fprintf(stderr,"[d3d9-draw-profile] 每次繪製 ns：配置=%llu 緩衝=%llu 常數=%llu 貼圖=%llu 狀態=%llu 後端=%llu\n",static_cast<unsigned long long>(profile_ns[0].exchange(0)/20000),static_cast<unsigned long long>(profile_ns[1].exchange(0)/20000),static_cast<unsigned long long>(profile_ns[2].exchange(0)/20000),static_cast<unsigned long long>(profile_ns[3].exchange(0)/20000),static_cast<unsigned long long>(profile_ns[4].exchange(0)/20000),static_cast<unsigned long long>(profile_ns[5].exchange(0)/20000));}
#include "d3d9_frame_capture.inc"
                        }
                        if(up){drop_binding(object.vertex_buffer);object.stream_offset=object.stream_stride=0;if(indexed)drop_binding(object.index_buffer);}
