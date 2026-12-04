    if(symbol=="LegacyXFile.CreateEnumObject" && (u(2)==4 || u(2)==8)){
        return nested_continuation(state,memory,symbol,[this,service,from_url=u(2)==8]
            (GuestState& guest,GuestMemory& data)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(guest,data,service);
            const auto file=call(0),source=call(1),out=call(3);
            const unsigned unit=x86_?4U:8U;
            const auto bits=static_cast<std::uint8_t>(unit*8);
            const auto finish=[&](std::uint32_t result){call.return_to(guest,result);return std::optional<std::uint32_t>{};};
            constexpr std::uint32_t bad_value=0x88760353U,bad_stream=0x88760355U;
            constexpr std::uint32_t bad_alloc=0x88760356U,url_not_found=0x8876035bU;
            constexpr std::size_t chunk_size=64U*1024U,limit=512U*1024U*1024U;
            if(!out)co_return finish(bad_value);
            try{
                data.store(GuestAddress{out},bits,0);
                if(!source)co_return finish(from_url?bad_value:bad_stream);
                GuestScratch scratch(*this,data,guest);
                const auto work=scratch.allocate(chunk_size+16);
                if(!work)co_return finish(bad_alloc);
                auto stream=source;
                std::uint64_t release_method=0;
                if(from_url){
                    // 透過 URLMon 使用既有的客體路徑、協定及存取規則。
                    const auto open=resolve("urlmon.dll","URLOpenBlockingStreamA").value;
                    data.store(GuestAddress{work},bits,0);
                    const auto hr=static_cast<std::uint32_t>(co_await service_callback::call(open,{0,source,work,0,0}));
                    if(hr&0x80000000U){
                        if(hr==0x8007000eU)co_return finish(bad_alloc);
                        if(hr==0x80070057U)co_return finish(bad_value);
                        co_return finish(url_not_found);
                    }
                    stream=data.load(GuestAddress{work},bits);
                    if(!stream)co_return finish(url_not_found);
                    const auto table=data.load(GuestAddress{stream},bits);
                    release_method=data.load(GuestAddress{table+2U*unit},bits);
                }
                const auto count=work+unit,buffer=work+16;
                std::vector<std::uint8_t> bytes;
                std::uint32_t read_result=0;
                try{
                    const auto table=data.load(GuestAddress{stream},bits);
                    const auto read_method=data.load(GuestAddress{table+3U*unit},bits);
                    data.check(GuestAddress{read_method},1,Access::Execute);
                    for(;;){
                        data.store(GuestAddress{count},32,0);
                        const auto hr=static_cast<std::uint32_t>(co_await service_callback::call(read_method,{stream,buffer,chunk_size,count}));
                        if(hr&0x80000000U){read_result=hr;break;}
                        const auto size=data.load(GuestAddress{count},32);
                        if(size>chunk_size || size>limit-bytes.size()){read_result=bad_value;break;}
                        const auto offset=bytes.size();
                        bytes.resize(offset+size);
                        if(size)data.read(GuestAddress{buffer},std::span(bytes).subspan(offset));
                        if(!size || hr==1)break;
                    }
                }catch(const MemoryFault&){read_result=bad_stream;}
                catch(const std::bad_alloc&){read_result=bad_alloc;}
                if(release_method)(void)co_await service_callback::call(release_method,{stream});
                if(read_result)co_return finish(read_result);
                const auto payload=scratch.allocate(std::max<std::size_t>(bytes.size(),1));
                if(!payload)co_return finish(bad_alloc);
                if(!bytes.empty())data.write(GuestAddress{payload},bytes);
                data.store(GuestAddress{work},bits,payload);
                data.store(GuestAddress{work+unit},32,bytes.size());
                co_return finish(static_cast<std::uint32_t>(nested_service(guest,data,"internal-d3d9",
                    "LegacyXFile.CreateEnumObject",{file,work,2,out})));
            }catch(const MemoryFault&){co_return finish(from_url?bad_value:bad_stream);}
            catch(const std::bad_alloc&){co_return finish(bad_alloc);}
        });
    }
