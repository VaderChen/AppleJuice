            // d3d8.dll：Direct3DCreate8 與 D3D8 介面中參數或結構和 D3D9 不同的方法（vtable 見 d3d8_interfaces.inc）。
            // 轉換後由 d8call 在合成的客體呼叫框架上執行同一份 D3D9 方法（同一套驗證、物件表、Metal 繪製與錄製狀態區塊），
            // 巢狀呼叫啟動的私有資料回呼併入本次呼叫收尾。所有 D3D9 完整呼叫本來就依序執行，合成框架共用一塊客體記憶體。
            if(symbol=="Direct3DCreate8"){
                // SDK 版本不檢查（D3D8.0 的 120 與 D3D8.1 的 220 都接受）；失敗回 NULL。
                auto d8native=make_metal_opengl(nullptr,1,1);require(bool(d8native),unavailable);
                auto d8factory=create(Kind::Factory,0,false,false,true);d8factory->native=std::move(d8native);result=d8factory->root;
            }else{
                const auto d8call=[&](std::string_view target,unsigned count,std::initializer_list<std::uint64_t> values)->std::uint32_t{
                    if(values.size()!=count)throw std::logic_error("D3D8 轉換的參數數目不符");
                    if(!bridge.legacy8_frame){const auto frame=allocate_heap(memory,256);require(frame!=0,out_of_memory);bridge.legacy8_frame=frame;}
                    const auto frame=bridge.legacy8_frame;GuestState nested=state;std::uint64_t slot=0;
                    // x86 stdcall：[esp] 返回位址、其後依序為參數。x64：前四個參數在 RCX／RDX／R8／R9，[rsp+8] 起為 home 區與堆疊參數。
                    if(x86_){memory.store(GuestAddress{frame},32,0);for(const auto item:values)memory.store(GuestAddress{frame+4+4*slot++},32,item);}
                    else{
                        constexpr std::array registers{Gpr::Rcx,Gpr::Rdx,Gpr::R8,Gpr::R9};memory.store(GuestAddress{frame},64,0);
                        for(const auto item:values){if(slot<4)nested.reg(registers[slot])=item;memory.store(GuestAddress{frame+8+8*slot++},64,item);}
                    }
                    nested.reg(Gpr::Rsp)=frame;
                    struct Sink {std::vector<GuestCallback>* previous;~Sink(){d3d9_nested_sink=previous;}} restore{std::exchange(d3d9_nested_sink,&private_callbacks)};
                    if(invoke_d3d9(nested,memory,WindowsServiceDescriptor{"internal-d3d9",target,count}))throw std::logic_error("D3D8 轉換的 D3D9 呼叫意外終止客體");
                    return static_cast<std::uint32_t>(nested.reg(Gpr::Rax));
                };
                const auto d8dot=symbol.find('.');require(d8dot!=std::string_view::npos);const auto d8prefix=symbol.substr(0,d8dot),d8method=symbol.substr(d8dot+1);
                GuestScratch d8scratch(*this,memory,state);
                const auto d8block=[&](std::size_t bytes){const auto at=d8scratch.allocate(bytes);require(at!=0,out_of_memory);return at;};
                const auto d8load=[&](std::uint64_t at){return memory.load(GuestAddress{at},pb);};
                // D3D8 handle 的擁有權記成內部物件的一個綁定：放開建立時的引用（連同對裝置的引用），物件仍由綁定保留。
                const auto d8adopt=[&](std::uint64_t pointer){auto entry=bridge.objects.at(pointer);require(entry->bound<UINT32_MAX);++entry->bound;release(pointer);return pointer;};
                const auto d8disown=[&](std::uint64_t pointer){if(pointer && bridge.objects.contains(pointer))drop_binding(pointer);};
                const auto d8handle=[](std::uint32_t& counter,const auto& used,std::uint32_t step){
                    for(;;){const auto candidate=counter;counter+=step;if(!counter)counter=1;if(candidate && !used.contains(candidate))return candidate;}};
                // D3D8 描述結構的 Size：與 LockRect／LockBox 相同的格式列距（X1R5G5B5 以 B5G5R5A1 計）。
                const auto d8size=[&](std::uint32_t layout,std::uint32_t width,std::uint32_t height,std::uint32_t depth)->std::uint32_t{
                    const auto native=depth_format(layout)?depth_format(layout):layout==24?86U:native_format(layout);if(!native)return 0;
                    const auto pitch=graphics_format_pitch(native,width,height);
                    return static_cast<std::uint32_t>(std::min<std::uint64_t>(UINT32_MAX,std::uint64_t{pitch[0]}*pitch[1]*depth));};
                // D3DCAPS8 是 D3DCAPS9 的前 53 個 DWORD：Caps2／Caps3 只留 D3D8 定義的位元，著色器版本夾在 vs_1_1／ps_1_4，常數上限 256。
                // Caps2 補 D3D8 專屬的 CANRENDERWINDOWED（引擎支援視窗繪製）；RasterCaps 清掉 D3D8 未定義的 SCISSORTEST、SLOPESCALEDEPTHBIAS、
                // DEPTHBIAS 與 MULTISAMPLE_TOGGLE，DEPTHBIAS 可用時改報 D3D8 的 ZBIAS（D3DRS_ZBIAS 換算成 DEPTHBIAS 實作）。
                const auto d8caps=[&](std::uint64_t target,std::uint64_t source){
                    auto data=read(source,212);const auto field=[&](unsigned index){return word(data,index*4U);};
                    put(data,12,(field(3)&0x321a0002U)|0x00080000U);put(data,16,field(4)&0x8000003fU);
                    put(data,36,(field(9)&~0x0f000000U)|((field(9)&0x04000000U)?0x4000U:0U));
                    put(data,196,std::min(field(49),0xfffe0101U));put(data,200,std::min(field(50),256U));put(data,204,std::min(field(51),0xffff0104U));
                    memory.write(GuestAddress{target},data);};
                // D3DPRESENT_PARAMETERS8 → D3D9：補 MultiSampleQuality＝0；COPY_VSYNC 換成 COPY＋間隔 ONE；D3D8 視窗模式只接受預設間隔，
                // 其餘交換效果不等垂直同步（IMMEDIATE），全螢幕沿用 FullScreen_PresentationInterval。
                const unsigned d8window=24,d8tail=d8window+ps,d9window=x86_?28U:32U,d9tail=d9window+ps;
                const auto d8present=[&](std::uint64_t source){
                    require(source!=0);const auto pp=read(source,d8tail+24);std::vector<std::uint8_t> data(d9tail+24);
                    std::memcpy(data.data(),pp.data(),20);const auto effect=word(pp,20);put(data,24,effect==4?3U:effect);
                    std::memcpy(data.data()+d9window,pp.data()+d8window,ps);std::memcpy(data.data()+d9tail,pp.data()+d8tail,20);
                    put(data,d9tail+20,word(pp,d8tail)?(effect==4?1U:0x80000000U):word(pp,d8tail+20));
                    const auto at=d8block(data.size());memory.write(GuestAddress{at},data);return at;};
                // 成功後寫回 D3D9 補上的寬、高、格式與後緩衝數（與 D3D9 的 presentation_writeback 相同的欄位，兩版位置一致）。
                const auto d8writeback=[&](std::uint64_t target,std::uint64_t source){memory.write(GuestAddress{target},read(source,16));};
                // D3D8 專屬 render state 的預設值（裝置建立與 Reset 後 D3D9 會重設 render 表）。
                const auto d8defaults=[&](Object& target){
                    target.render[10]=0;target.render[30]=0;target.render[40]=0;target.render[47]=0;target.render[164]=0x3f800000U;
                    target.render[153]=target.software_vertex?1U:0U;target.legacy8_base_vertex=0;};
                if(d8prefix=="D3D8Factory"){
                    const auto d8factory=get(arg(0),Kind::Factory)->root;
                    if(d8method=="CreateDevice"){
                        require(arg(6)!=0);store_pointer(arg(6),0);const auto pp=d8present(arg(5));
                        result=d8call("Factory.CreateDevice",7,{d8factory,arg(1),arg(2),arg(3),arg(4),pp,arg(6)});
                        if(!result){d8writeback(arg(5),pp);d8defaults(*get(d8load(arg(6)),Kind::Device));}
                    }else if(d8method=="GetAdapterIdentifier"){
                        // D3DADAPTER_IDENTIFIER8 沒有 D3D9 的 DeviceName[32]：Driver／Description 之後直接接 DriverVersion～WHQLLevel（44 位元組）。
                        require(arg(3)!=0);const auto at=d8block(1104);
                        // D3D8 的旗標 2 是 D3DENUM_NO_WHQL_LEVEL，D3D9 的旗標 2 是 D3DENUM_WHQL_LEVEL（意義相反）。
                        result=d8call("Factory.GetAdapterIdentifier",4,{d8factory,arg(1),(u(2)&2U)?0U:2U,at});
                        if(!result){const auto source=read(at,1100);std::vector<std::uint8_t> data(1068);std::copy_n(source.begin(),1024,data.begin());std::copy_n(source.begin()+1056,44,data.begin()+1024);memory.write(GuestAddress{arg(3)},data);}
                    }else if(d8method=="GetAdapterModeCount" || d8method=="EnumAdapterModes"){
                        // D3D8 不分格式列舉：先列 X8R8G8B8，再列 R5G6B5，每筆 D3DDISPLAYMODE 帶自己的格式。
                        const auto first=d8call("Factory.GetAdapterModeCount",3,{d8factory,arg(1),22});
                        if(d8method=="GetAdapterModeCount")result=first+d8call("Factory.GetAdapterModeCount",3,{d8factory,arg(1),23});
                        else result=u(2)<first?d8call("Factory.EnumAdapterModes",5,{d8factory,arg(1),22,u(2),arg(3)}):d8call("Factory.EnumAdapterModes",5,{d8factory,arg(1),23,u(2)-first,arg(3)});
                    }else if(d8method=="CheckDeviceMultiSampleType")result=d8call("Factory.CheckDeviceMultiSampleType",7,{d8factory,arg(1),arg(2),arg(3),arg(4),arg(5),0});
                    else if(d8method=="GetDeviceCaps"){require(arg(3)!=0);const auto at=d8block(304);result=d8call("Factory.GetDeviceCaps",4,{d8factory,arg(1),arg(2),at});if(!result)d8caps(arg(3),at);}
                    else throw HostCallFault("尚未實作 Direct3D 8 方法："+std::string(symbol));
                }else if(d8prefix=="D3D8SwapChain"){
                    const auto d8chain=get(arg(0),Kind::SwapChain)->root;
                    if(d8method=="Present")result=d8call("SwapChain.Present",6,{d8chain,arg(1),arg(2),arg(3),arg(4),0});
                    else throw HostCallFault("尚未實作 Direct3D 8 方法："+std::string(symbol));
                }else if(d8prefix=="D3D8Texture" || d8prefix=="D3D8CubeTexture" || d8prefix=="D3D8VolumeTexture" || d8prefix=="D3D8Surface" || d8prefix=="D3D8Volume"){
                    // D3DSURFACE_DESC8／D3DVOLUME_DESC8 多 Size、沒有 MultiSampleQuality：以 D3D9 的 GetDesc／GetLevelDesc 取得後改排。
                    const bool level=d8method=="GetLevelDesc",volume=d8prefix=="D3D8VolumeTexture" || d8prefix=="D3D8Volume";require(level || d8method=="GetDesc");
                    const auto target=arg(level?2:1);require(target!=0);const auto at=d8block(32);
                    const std::string_view source_method=d8prefix=="D3D8Texture"?"Texture.GetLevelDesc":d8prefix=="D3D8CubeTexture"?"CubeTexture.GetLevelDesc":
                        d8prefix=="D3D8VolumeTexture"?"VolumeTexture.GetLevelDesc":d8prefix=="D3D8Surface"?"Surface.GetDesc":"Volume.GetDesc";
                    result=level?d8call(source_method,3,{arg(0),arg(1),at}):d8call(source_method,2,{arg(0),at});
                    if(!result){
                        const auto d9=read(at,volume?28:32);std::array<std::uint32_t,8> d8{};
                        if(volume)d8={word(d9,0),word(d9,4),word(d9,8),word(d9,12),d8size(word(d9,0),word(d9,16),word(d9,20),word(d9,24)),word(d9,16),word(d9,20),word(d9,24)};
                        else d8={word(d9,0),word(d9,4),word(d9,8),word(d9,12),d8size(word(d9,0),word(d9,24),word(d9,28),1),word(d9,16),word(d9,24),word(d9,28)};
                        memory.write(GuestAddress{target},std::span(reinterpret_cast<const std::uint8_t*>(d8.data()),sizeof(d8)));
                    }
                }else if(d8prefix=="D3D8Device"){
                    auto d8device=get(arg(0),Kind::Device);require(bool(d8device->legacy8_state));auto& d8state=*d8device->legacy8_state;const auto d8self=d8device->root;
                    if(d8method=="ResourceManagerDiscardBytes")result=d8call("Device.EvictManagedResources",1,{d8self});
                    else if(d8method=="GetDeviceCaps"){require(arg(1)!=0);const auto at=d8block(304);result=d8call("Device.GetDeviceCaps",2,{d8self,at});if(!result)d8caps(arg(1),at);}
                    else if(d8method=="GetDisplayMode")result=d8call("Device.GetDisplayMode",3,{d8self,0,arg(1)});
                    else if(d8method=="CreateAdditionalSwapChain"){const auto pp=d8present(arg(1));result=d8call("Device.CreateAdditionalSwapChain",3,{d8self,pp,arg(2)});if(!result)d8writeback(arg(1),pp);}
                    else if(d8method=="Reset"){const auto pp=d8present(arg(1));result=d8call("Device.Reset",2,{d8self,pp});if(!result){d8writeback(arg(1),pp);d8defaults(*d8device);}}
                    else if(d8method=="GetBackBuffer")result=d8call("Device.GetBackBuffer",5,{d8self,0,arg(1),arg(2),arg(3)});
                    else if(d8method=="GetRasterStatus")result=d8call("Device.GetRasterStatus",3,{d8self,0,arg(1)});
                    else if(d8method=="SetGammaRamp")result=d8call("Device.SetGammaRamp",4,{d8self,0,arg(1),arg(2)});
                    else if(d8method=="GetGammaRamp")result=d8call("Device.GetGammaRamp",3,{d8self,0,arg(1)});
                    // 建立資源：D3D9 版本多出的 pSharedHandle 一律 NULL，RenderTarget／DepthStencil 的 MultisampleQuality 為 0、Discard 為 FALSE。
                    else if(d8method=="CreateTexture")result=d8call("Device.CreateTexture",9,{d8self,arg(1),arg(2),arg(3),arg(4),arg(5),arg(6),arg(7),0});
                    else if(d8method=="CreateVolumeTexture")result=d8call("Device.CreateVolumeTexture",10,{d8self,arg(1),arg(2),arg(3),arg(4),arg(5),arg(6),arg(7),arg(8),0});
                    else if(d8method=="CreateCubeTexture")result=d8call("Device.CreateCubeTexture",8,{d8self,arg(1),arg(2),arg(3),arg(4),arg(5),arg(6),0});
                    else if(d8method=="CreateVertexBuffer")result=d8call("Device.CreateVertexBuffer",7,{d8self,arg(1),arg(2),arg(3),arg(4),arg(5),0});
                    else if(d8method=="CreateIndexBuffer")result=d8call("Device.CreateIndexBuffer",7,{d8self,arg(1),arg(2),arg(3),arg(4),arg(5),0});
                    else if(d8method=="CreateRenderTarget")result=d8call("Device.CreateRenderTarget",9,{d8self,arg(1),arg(2),arg(3),arg(4),0,arg(5),arg(6),0});
                    else if(d8method=="CreateDepthStencilSurface")result=d8call("Device.CreateDepthStencilSurface",9,{d8self,arg(1),arg(2),arg(3),arg(4),0,0,arg(5),0});
                    else if(d8method=="CreateImageSurface"){
                        // 系統記憶體影像表面：與 CreateOffscreenPlainSurface（SYSTEMMEM）相同，但 D3D8 允許任何可鎖定的格式（含 DXT 壓縮）。
                        require(arg(4)!=0);store_pointer(arg(4),0);const auto width=u(1),height=u(2),layout=u(3);
                        require(width && height && width<=16384 && height<=16384 && std::uint64_t{width}*height<=64*1024*1024 && !depth_format(layout));
                        const auto native=layout==24?86U:native_format(layout);require(native!=0);
                        auto surface=create(Kind::Surface,d8self);
                        try{surface->width=width;surface->height=height;surface->format=layout;surface->pool=2;const auto pitch=graphics_format_pitch(native,width,height);const auto bytes=std::size_t(pitch[0])*pitch[1];surface->storage=reserve_gpu_memory(bytes);surface->pixels.resize(bytes);}
                        catch(...){release(surface->root);throw;}
                        store_pointer(arg(4),surface->root);
                    }else if(d8method=="CopyRects"){
                        // 等尺寸、同格式的矩形複製：預設池之間用 StretchRect（GPU、無過濾），系統記憶體到預設池用 UpdateSurface；
                        // 其餘組合、同一表面或 GPU 路徑拒絕時以 CPU 逐列複製（讀寫路徑與 Media Foundation 共用 media_d3d9_surface）。
                        auto source=get(arg(1),Kind::Surface),target=get(arg(4),Kind::Surface);
                        require(surface_device(*source)->root==d8self && surface_device(*target)->root==d8self && source->format==target->format &&
                                !source->multisample && !target->multisample && !source->mapped && !target->mapped && !depth_format(source->format));
                        const auto rects=arg(2)?u(3):1U;require(rects<=65536);
                        std::vector<std::array<std::uint32_t,6>> copies;copies.reserve(rects);
                        for(unsigned i=0;i<rects;++i){
                            std::array<std::uint32_t,6> c{0,0,source->width,source->height,0,0};
                            if(arg(2)){const auto rect=read(arg(2)+16ULL*i,16);for(unsigned k=0;k<4;++k)c[k]=word(rect,k*4);}
                            c[4]=c[0];c[5]=c[1];if(arg(5)){const auto point=read(arg(5)+8ULL*i,8);c[4]=word(point,0);c[5]=word(point,4);}
                            require(c[0]<c[2] && c[1]<c[3] && c[2]<=source->width && c[3]<=source->height && c[4]<=target->width && c[5]<=target->height &&
                                    c[2]-c[0]<=target->width-c[4] && c[3]-c[1]<=target->height-c[5]);
                            copies.push_back(c);
                        }
                        std::size_t done=0;
                        if(source->root!=target->root && target->pool==0 && (source->pool==0 || source->pool==2)){
                            const auto rect=d8block(32);
                            for(;done<copies.size();++done){
                                const auto& c=copies[done];const std::array<std::uint32_t,8> words{c[0],c[1],c[2],c[3],c[4],c[5],c[4]+c[2]-c[0],c[5]+c[3]-c[1]};
                                memory.write(GuestAddress{rect},std::span(reinterpret_cast<const std::uint8_t*>(words.data()),sizeof(words)));
                                const auto copied=source->pool==0?d8call("Device.StretchRect",6,{d8self,source->root,rect,target->root,rect+16,0}):
                                    d8call("Device.UpdateSurface",5,{d8self,source->root,rect,target->root,rect+16});
                                if(copied)break;
                            }
                        }
                        if(done<copies.size()){
                            // CPU 退路讀寫與 LockRect 相同的表面資料：read_surface／write_surface 處理 16 位元後緩衝的 BGRA8 原生資源（X1R5G5B5 以 B5G5R5A1 排列）
                            // 並標記貼圖需要重新上傳。同一表面時先複製來源，重疊的矩形依複製前的內容。
                            const auto layout=source->format==24?86U:native_format(source->format);const unsigned block=graphics_format_bc_family(layout)?4U:1U;
                            const auto unit=graphics_format_pitch(layout,block,block)[0];
                            const auto source_pitch=graphics_format_pitch(layout,source->width,source->height)[0],target_pitch=graphics_format_pitch(layout,target->width,target->height)[0];
                            read_surface(*source);if(target->root!=source->root)read_surface(*target);
                            const auto from=source->pixels;auto& to=target->pixels;
                            for(;done<copies.size();++done){
                                const auto& c=copies[done];
                                require(!(c[0]%block) && !(c[1]%block) && !(c[4]%block) && !(c[5]%block) && (!(c[2]%block) || c[2]==source->width) && (!(c[3]%block) || c[3]==source->height));
                                const auto columns=(c[2]-c[0]+block-1)/block,lines=(c[3]-c[1]+block-1)/block;const auto bytes=std::size_t{columns}*unit;
                                for(unsigned y=0;y<lines;++y){
                                    const auto in=std::size_t{c[1]/block+y}*source_pitch+std::size_t{c[0]/block}*unit,out=std::size_t{c[5]/block+y}*target_pitch+std::size_t{c[4]/block}*unit;
                                    require(in+bytes<=from.size() && out+bytes<=to.size());std::memcpy(to.data()+out,from.data()+in,bytes);
                                }
                            }
                            write_surface(*target);
                        }
                    }else if(d8method=="GetFrontBuffer")result=d8call("Device.GetFrontBufferData",3,{d8self,0,arg(1)});
                    else if(d8method=="SetRenderTarget"){
                        // NULL 目標保留目前的 render target；深度表面 NULL 表示停用深度緩衝。
                        result=arg(1)?d8call("Device.SetRenderTarget",3,{d8self,0,arg(1)}):0U;
                        if(!result)result=d8call("Device.SetDepthStencilSurface",2,{d8self,arg(2)});
                    }else if(d8method=="GetRenderTarget")result=d8call("Device.GetRenderTarget",3,{d8self,0,arg(1)});
                    else if(d8method=="CreateStateBlock" || d8method=="EndStateBlock"){
                        const bool created=d8method=="CreateStateBlock";const auto token_at=arg(created?2:1);require(token_at!=0);const auto out=d8block(8);
                        result=created?d8call("Device.CreateStateBlock",3,{d8self,arg(1),out}):d8call("Device.EndStateBlock",2,{d8self,out});
                        if(!result){const auto block=d8adopt(d8load(out));const auto token=d8handle(d8state.next_block,d8state.state_blocks,1);d8state.state_blocks.emplace(token,block);memory.store(GuestAddress{token_at},32,token);}
                    }else if(d8method=="ApplyStateBlock" || d8method=="CaptureStateBlock" || d8method=="DeleteStateBlock"){
                        const auto found=d8state.state_blocks.find(u(1));require(found!=d8state.state_blocks.end());
                        if(d8method=="DeleteStateBlock"){const auto block=found->second;d8state.state_blocks.erase(found);d8disown(block);}
                        else result=d8call(d8method=="ApplyStateBlock"?"StateBlock.Apply":"StateBlock.Capture",1,{found->second});
                    }else if(d8method=="GetInfo")result=u(1)<4?0x80004005U:1U; // 保留的資訊編號回 E_FAIL，其餘裝置資訊不提供（S_FALSE）。
                    else if(d8method=="DrawIndexedPrimitive")result=d8call("Device.DrawIndexedPrimitive",7,{d8self,arg(1),d8device->legacy8_base_vertex,arg(2),arg(3),arg(4),arg(5)});
                    else if(d8method=="ProcessVertices")result=d8call("Device.ProcessVertices",7,{d8self,arg(1),arg(2),arg(3),arg(4),0,arg(5)});
                    else if(d8method=="SetStreamSource")result=d8call("Device.SetStreamSource",5,{d8self,arg(1),arg(2),0,arg(3)});
                    else if(d8method=="GetStreamSource"){const auto offset=d8block(8);result=d8call("Device.GetStreamSource",5,{d8self,arg(1),arg(2),offset,arg(3)});}
                    // BaseVertexIndex 跟索引緩衝一起屬於裝置狀態：錄製中寫入錄製副本（巢狀 SetIndices 已記入遮罩 (4,5)），由狀態區塊一併擷取與套用。
                    else if(d8method=="SetIndices"){result=d8call("Device.SetIndices",2,{d8self,arg(1)});if(!result)(d8device->recording?*d8device->recording:*d8device).legacy8_base_vertex=u(2);}
                    else if(d8method=="GetIndices"){require(arg(2)!=0);result=d8call("Device.GetIndices",2,{d8self,arg(1)});if(!result)memory.store(GuestAddress{arg(2)},32,d8device->legacy8_base_vertex);}
                    else if(d8method=="CreateVertexShader"){
                        // D3DVSD 宣告 → D3DVERTEXELEMENT9：每個 STREAM 重新計算位移，SKIP 只前進位移，CONST 的常數在 SetVertexShader 時載入，
                        // EXT 略過；鑲嵌器輸入（TESSNORMAL／TESSUV）不產生頂點元素（已知限制）。
                        require(arg(1)!=0 && arg(3)!=0);
                        D3D8VertexShader entry;std::vector<std::uint8_t> elements;std::bitset<17> inputs;
                        constexpr std::array<unsigned,8> sizes{4,8,12,16,4,4,4,8};
                        bool streaming=false,tessellating=false;unsigned stream=0,position=0;
                        for(std::uint64_t at=0;;){
                            require(at<65536);
                            const auto token=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)+4*at++},32));entry.declaration_tokens.push_back(token);
                            if(token==UINT32_MAX)break;
                            const auto type=token>>29;
                            if(type==0)require(token==0);
                            else if(type==1){require(!(token&0x0ffffff0U));tessellating=(token&0x10000000U)!=0;streaming=!tessellating;stream=token&15U;position=0;}
                            else if(type==2){
                                require(streaming);
                                if(token&0x10000000U)position+=4*((token>>16)&15U);
                                else{
                                    const auto reg=token&31U,datatype=(token>>16)&15U;require(reg<17 && datatype<sizes.size() && !inputs.test(reg) && position<=0xffffU);inputs.set(reg);
                                    const auto usage=d3d8_register_usage(reg);
                                    const std::array<std::uint8_t,8> element{static_cast<std::uint8_t>(stream),0,static_cast<std::uint8_t>(position),static_cast<std::uint8_t>(position>>8),static_cast<std::uint8_t>(datatype),0,usage[0],usage[1]};
                                    elements.insert(elements.end(),element.begin(),element.end());position+=sizes[datatype];
                                }
                            }else if(type==3)require(tessellating);
                            else if(type==4 || type==5){
                                const auto words=type==4?4U*((token>>25)&15U):(token>>24)&31U;require(words<=65536-at);
                                std::vector<std::uint8_t> payload(std::size_t{words}*4);if(words)memory.read(GuestAddress{arg(1)+4*at},payload);
                                for(unsigned k=0;k<words;++k)entry.declaration_tokens.push_back(word(payload,k*4U));
                                if(type==4 && words){require((token&127U)+words/4<=256);entry.constants.emplace_back(token&127U,std::move(payload));}
                                at+=words;
                            }else require(false);
                        }
                        const std::array<std::uint8_t,8> terminator{0xff,0,0,0,17,0,0,0};elements.insert(elements.end(),terminator.begin(),terminator.end());
                        std::vector<std::uint8_t> code;
                        if(arg(2)){
                            // D3D9 的 vs_1_1 要以 dcl 宣告輸入暫存器：版本改為 1.1，依宣告的暫存器插入同語意的 dcl（與頂點元素的用途一致）。
                            code=shader_code(arg(2));const auto version=word(code,0);require(version==0xfffe0100U || version==0xfffe0101U);
                            entry.function_tokens.resize(code.size()/4);std::memcpy(entry.function_tokens.data(),code.data(),code.size());
                            std::vector<std::uint32_t> words{0xfffe0101U};
                            for(unsigned reg=0;reg<16;++reg)if(inputs.test(reg)){const auto usage=d3d8_register_usage(reg);words.insert(words.end(),{0x1fU,0x80000000U|usage[0]|(std::uint32_t{usage[1]}<<16),0x900f0000U|reg});}
                            words.insert(words.end(),entry.function_tokens.begin()+1,entry.function_tokens.end());
                            code.resize(words.size()*4);std::memcpy(code.data(),words.data(),code.size());
                        }
                        const auto declaration_at=d8block(elements.size()),code_at=code.empty()?0:d8block(code.size()),out=d8block(8);
                        memory.write(GuestAddress{declaration_at},elements);if(code_at)memory.write(GuestAddress{code_at},code);
                        result=d8call("Device.CreateVertexDeclaration",3,{d8self,declaration_at,out});
                        if(!result){
                            entry.declaration=d8adopt(d8load(out));
                            if(code_at){memory.store(GuestAddress{out},pb,0);result=d8call("Device.CreateVertexShader",3,{d8self,code_at,out});if(!result)entry.shader=d8adopt(d8load(out));}
                            if(result)d8disown(entry.declaration);
                            else{const auto handle=d8handle(d8state.next_vertex,d8state.vertex_shaders,2);d8state.vertex_shaders.emplace(handle,std::move(entry));memory.store(GuestAddress{arg(3)},32,handle);}
                        }
                    }else if(d8method=="SetVertexShader"){
                        // 偶數為 FVF（固定管線）；奇數為 CreateVertexShader 的 handle：設定頂點宣告與著色器（固定管線宣告為 NULL 著色器），再載入宣告中的常數。
                        const auto handle=u(1);
                        if(!(handle&1U)){result=d8call("Device.SetVertexShader",2,{d8self,0});if(!result)result=d8call("Device.SetFVF",2,{d8self,handle});}
                        else{
                            const auto found=d8state.vertex_shaders.find(handle);require(found!=d8state.vertex_shaders.end());const auto& entry=found->second;
                            result=d8call("Device.SetVertexDeclaration",2,{d8self,entry.declaration});
                            if(!result)result=d8call("Device.SetVertexShader",2,{d8self,entry.shader});
                            // 經 SetVertexShaderConstantF 載入：狀態區塊錄製中照 D3D9 記入遮罩，否則寫入常駐常數區。
                            for(const auto& [first,payload]:entry.constants){
                                if(result)break;const auto at=d8block(payload.size());memory.write(GuestAddress{at},payload);
                                result=d8call("Device.SetVertexShaderConstantF",4,{d8self,first,at,payload.size()/16});
                            }
                        }
                    }else if(d8method=="GetVertexShader"){
                        // 由目前的 D3D9 綁定反查（狀態區塊套用後也正確）：著色器、FVF，或固定管線宣告。
                        require(arg(1)!=0);std::uint32_t handle=0;
                        if(d8device->shaders[0]){for(const auto& [key,entry]:d8state.vertex_shaders)if(entry.shader==d8device->shaders[0]){handle=key;if(entry.declaration==d8device->vertex_declaration)break;}}
                        else if(d8device->fvf)handle=d8device->fvf;
                        else for(const auto& [key,entry]:d8state.vertex_shaders)if(!entry.shader && entry.declaration && entry.declaration==d8device->vertex_declaration){handle=key;break;}
                        memory.store(GuestAddress{arg(1)},32,handle);
                    }else if(d8method=="DeleteVertexShader"){
                        const auto found=d8state.vertex_shaders.find(u(1));require(found!=d8state.vertex_shaders.end());
                        if(found->second.shader && d8device->shaders[0]==found->second.shader)(void)d8call("Device.SetVertexShader",2,{d8self,0});
                        const auto entry=std::move(found->second);d8state.vertex_shaders.erase(found);d8disown(entry.shader);d8disown(entry.declaration);
                    }else if(d8method=="GetVertexShaderDeclaration" || d8method=="GetVertexShaderFunction" || d8method=="GetPixelShaderFunction"){
                        // 傳回建立時的原始 D3D8 token；資料指標為 NULL 時只回報大小，緩衝不足時回報大小並回 D3DERR_MOREDATA。固定管線著色器沒有函式（大小 0）。
                        require(arg(3)!=0);const std::vector<std::uint32_t>* tokens=nullptr;
                        if(d8method=="GetPixelShaderFunction"){const auto found=d8state.pixel_shaders.find(u(1));require(found!=d8state.pixel_shaders.end());tokens=&found->second.function_tokens;}
                        else{const auto found=d8state.vertex_shaders.find(u(1));require(found!=d8state.vertex_shaders.end());tokens=d8method=="GetVertexShaderDeclaration"?&found->second.declaration_tokens:&found->second.function_tokens;}
                        const auto bytes=static_cast<std::uint32_t>(tokens->size()*4);
                        if(arg(2) && memory.load(GuestAddress{arg(3)},32)<bytes)result=0x88760867U;
                        else if(arg(2) && bytes)memory.write(GuestAddress{arg(2)},std::span(reinterpret_cast<const std::uint8_t*>(tokens->data()),bytes));
                        memory.store(GuestAddress{arg(3)},32,bytes);
                    }else if(d8method=="CreatePixelShader"){
                        // ps_1_0～1_4；D3D9 沒有 ps_1_0，改標 1.1（指令集為其超集）。
                        require(arg(1)!=0 && arg(2)!=0);auto code=shader_code(arg(1));const auto version=word(code,0);require(version>=0xffff0100U && version<=0xffff0104U);
                        D3D8PixelShader entry;entry.function_tokens.resize(code.size()/4);std::memcpy(entry.function_tokens.data(),code.data(),code.size());
                        put(code,0,std::max(version,0xffff0101U));
                        const auto code_at=d8block(code.size()),out=d8block(8);memory.write(GuestAddress{code_at},code);
                        result=d8call("Device.CreatePixelShader",3,{d8self,code_at,out});
                        if(!result){entry.shader=d8adopt(d8load(out));const auto handle=d8handle(d8state.next_pixel,d8state.pixel_shaders,1);d8state.pixel_shaders.emplace(handle,std::move(entry));memory.store(GuestAddress{arg(2)},32,handle);}
                    }else if(d8method=="SetPixelShader"){
                        std::uint64_t shader=0;if(u(1)){const auto found=d8state.pixel_shaders.find(u(1));require(found!=d8state.pixel_shaders.end());shader=found->second.shader;}
                        result=d8call("Device.SetPixelShader",2,{d8self,shader});
                    }else if(d8method=="GetPixelShader"){
                        require(arg(1)!=0);std::uint32_t handle=0;
                        if(d8device->shaders[1])for(const auto& [key,entry]:d8state.pixel_shaders)if(entry.shader==d8device->shaders[1]){handle=key;break;}
                        memory.store(GuestAddress{arg(1)},32,handle);
                    }else if(d8method=="DeletePixelShader"){
                        const auto found=d8state.pixel_shaders.find(u(1));require(found!=d8state.pixel_shaders.end());
                        if(d8device->shaders[1]==found->second.shader)(void)d8call("Device.SetPixelShader",2,{d8self,0});
                        const auto shader=found->second.shader;d8state.pixel_shaders.erase(found);d8disown(shader);
                    }else throw HostCallFault("尚未實作 Direct3D 8 方法："+std::string(symbol));
                }else throw HostCallFault("尚未實作 Direct3D 8 方法："+std::string(symbol));
            }
