    // Windows 的 d3d11／d3d10 經 dxgi.dll 的公開入口建立工廠，再以工廠虛擬表的 CreateSwapChain 建立交換鏈；遊戲內覆蓋層與錄影工具
    // 攔截的就是這兩處，遊戲自己不建立工廠時只能靠這條路徑掛上。只有 dxgi 入口開頭已被改寫時才循相同順序建立，其餘沿用內部的直接建立。
    struct D3dCreationExport {std::string_view symbol,base;unsigned shared,outputs;}; // shared：兩種形式共同的前段引數；outputs：裝置起的輸出數。
    static constexpr std::array<D3dCreationExport,8> creation_exports{{
        {"D3D11CreateDevice",{},7,3},{"D3D11CreateDeviceAndSwapChain","D3D11CreateDevice",7,3},
        {"D3D10CreateDevice",{},5,1},{"D3D10CreateDeviceAndSwapChain","D3D10CreateDevice",5,1},
        {"D3D10CreateDevice1",{},6,1},{"D3D10CreateDeviceAndSwapChain1","D3D10CreateDevice1",6,1},
        {"D3DX10CreateDevice",{},4,1},{"D3DX10CreateDeviceAndSwapChain","D3DX10CreateDevice",4,1}}};
    static thread_local bool creating_through_exports=false; // 巢狀的直接建立不得再循公開入口。
    const auto creation=symbol.find("CreateDevice")==symbol.npos || creating_through_exports || graphics_local()?creation_exports.end():
        std::find_if(creation_exports.begin(),creation_exports.end(),[&](const auto& entry){return entry.symbol==symbol;});
    if(creation!=creation_exports.end()){
        const auto rewritten=[&](std::string_view name)->std::uint64_t{
            const auto base=find_module(u"dxgi.dll");const auto* image=module_image(base);
            if(!image || !runtime_.builtin_images.contains(base))return 0;
            const auto ordinal=image->export_names.find(std::string(name));if(ordinal==image->export_names.end())return 0;
            // 與內建模組產生的公開入口相同：可搬移的無作用指令，之後是間接尾跳躍。
            constexpr std::array<std::uint8_t,4> entry32{0x8b,0xff,0xff,0x25};
            constexpr std::array<std::uint8_t,10> entry64{0x48,0x8d,0xa4,0x24,0,0,0,0,0xff,0x25};
            const auto expected=x86_?std::span<const std::uint8_t>(entry32):std::span<const std::uint8_t>(entry64);
            const auto target=base+image->export_ordinals.at(ordinal->second);
            std::array<std::uint8_t,10> actual{};const auto bytes=std::span(actual).first(expected.size());
            memory.read(GuestAddress{target},bytes);
            return std::equal(bytes.begin(),bytes.end(),expected.begin())?0:target;
        };
        constexpr std::string_view kind="經公開入口建立 D3D 裝置";
        const bool resumed=service_callback::completed(this,threads_.current,kind,state);
        const auto factory_entry=resumed?0:[&]{const auto entry=rewritten("CreateDXGIFactory1");return entry?entry:rewritten("CreateDXGIFactory");}();
        if(resumed || factory_entry)return nested_continuation(state,memory,kind,[this,service,entry=*creation,factory_entry]
            (GuestState& guest,GuestMemory& data)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall args(guest,data,service);
            const std::uint8_t bits=x86_?32:64;const unsigned unit=bits/8;
            const auto finish=[&](std::uint32_t status){args.return_to(guest,status);return std::optional<std::uint32_t>{};};
            const auto direct=[&](std::string_view name,const std::vector<std::uint64_t>& values){
                struct Scope {Scope(){creating_through_exports=true;}~Scope(){creating_through_exports=false;}} scope;
                return static_cast<std::uint32_t>(nested_service(guest,data,service.family,name,values));
            };
            std::vector<std::uint64_t> values;for(unsigned i=0;i<service.arguments;++i)values.push_back(args(i));
            const bool swapping=!entry.base.empty();
            const auto description=swapping?args(entry.shared):0,swap_output=swapping?args(entry.shared+1):0;
            struct Temporary {
                WindowsServices& self;GuestMemory& data;GuestState& guest;std::uint64_t pointer{};
                ~Temporary(){if(pointer)(void)self.free_heap(data,pointer,guest);}
            } scratch{*this,data,guest,allocate_heap(data,48)};
            if(!scratch.pointer)co_return finish(0x8007000eU);
            const auto iid=scratch.pointer,factory_at=iid+16,device_at=iid+24,context_at=iid+32;
            data.fill(GuestAddress{iid},0,48);data.write(GuestAddress{iid},IID_IDXGIFactory);
            // 指定配接器時工廠早已由呼叫端建立，不再經過公開入口；建立交換鏈仍需要一個工廠。
            std::uint32_t status=0;
            if(!args(0))status=co_await service_callback::call(factory_entry,{iid,factory_at});
            else if(description && swap_output)status=static_cast<std::uint32_t>(nested_service(guest,data,"dxgi.dll","CreateDXGIFactory",{iid,factory_at}));
            const auto factory=status&0x80000000U?0:data.load(GuestAddress{factory_at},bits);
            if(status&0x80000000U)co_return finish(status);
            const auto method=[&](std::uint64_t object,unsigned slot){return data.load(GuestAddress{data.load(GuestAddress{object},bits)+std::uint64_t{slot}*unit},bits);};
            if(!description || !swap_output || !factory)status=direct(entry.symbol,values);
            else{
                // 先建立裝置，再經工廠的方法建立交換鏈；失敗時不留下任何輸出。
                const auto device_output=args(entry.shared+2),context_output=entry.outputs>2?args(entry.shared+4):0;
                bool writable=true;
                try{
                    data.check(GuestAddress{swap_output},unit,Access::Write);data.store(GuestAddress{swap_output},bits,0);
                    for(const auto output:{device_output,context_output})if(output){data.check(GuestAddress{output},unit,Access::Write);data.store(GuestAddress{output},bits,0);}
                }catch(const MemoryFault&){writable=false;}
                if(!writable)status=0x80070057U;
                else{
                    std::vector<std::uint64_t> plain(values.begin(),values.begin()+entry.shared);plain.push_back(device_at);
                    if(entry.outputs>2){plain.push_back(args(entry.shared+3));plain.push_back(context_output?context_at:0);}
                    status=direct(entry.base,plain);
                }
                if(!(status&0x80000000U)){
                    const auto device=data.load(GuestAddress{device_at},bits),context=context_output?data.load(GuestAddress{context_at},bits):0;
                    status=co_await service_callback::call(method(factory,10),{factory,device,description,swap_output});
                    const bool failed=status&0x80000000U;
                    if(context){if(failed)(void)co_await service_callback::call(method(context,2),{context});else data.store(GuestAddress{context_output},bits,context);}
                    if(failed || !device_output)(void)co_await service_callback::call(method(device,2),{device});
                    else data.store(GuestAddress{device_output},bits,device);
                }
            }
            if(factory)(void)co_await service_callback::call(method(factory,2),{factory});
            co_return finish(status);
        });
    }
