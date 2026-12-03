// GDI 列印處理器持有工作資料、印表機 DC，以及生命週期與控制代碼相同的客體 DEVMODE。
if(service.family=="gdi32.dll"){
    const auto close_reader=[&](PrintingState::Reader& reader){
        if(reader.dc)nested_service(state,memory,"gdi32.dll","DeleteDC",{reader.dc});
        for(const auto& mode:reader.modes)if(mode.guest)free_heap(memory,mode.guest,state);
    };
    if(name=="GdiGetSpoolFileHandle"){
        if(!arg(0) || !arg(1) || !arg(2))return fail(87);
        std::uint64_t id=0;
        try{
            if(!available || printer_forms::fold(read_utf16(memory,GuestAddress{arg(0)}))!=u"win64 pdf")return fail(1801);
            const auto* job=document_job(read_utf16(memory,GuestAddress{arg(2)}));
            if(!job)return fail(1801);
            const auto size=memory.load(GuestAddress{arg(1)+68},16);
            const auto extra=memory.load(GuestAddress{arg(1)+70},16);
            if(size<72)return fail(13);
            std::vector<std::uint8_t> initial(size+extra);
            memory.read(GuestAddress{arg(1)},initial);
            id=runtime_.allocate_wait_handle();
            auto& reader=printing_->readers.try_emplace(id).first->second;
            reader.spool=job->spool;
            reader.modes.push_back({0,0,initial.size(),0});
            reader.modes.front().guest=allocate_heap(memory,initial.size());
            if(!reader.modes.front().guest)throw std::bad_alloc{};
            memory.write(GuestAddress{reader.modes.front().guest},initial);
            // 工作 DEVMODE 的私有尾端原樣交給處理器；本機 PDF DC 只解讀公開的列印設定。
            const GuestAddress private_size{reader.modes.front().guest+70};
            if(extra)memory.store(private_size,16,0);
            reader.dc=create_printer_dc(memory,reader.modes.front().guest,true,false);
            if(extra)memory.store(private_size,16,extra);
            if(reader.dc)return finish(id);
        }catch(const MemoryFault&){last_error_=998;}
        catch(const std::bad_alloc&){last_error_=8;}
        const auto found=printing_->readers.find(id);
        if(found!=printing_->readers.end()){
            close_reader(found->second);
            printing_->readers.erase(found);
        }
        return finish(0);
    }
    const auto found=printing_->readers.find(arg(0));
    if(found==printing_->readers.end())return fail(6);
    auto& reader=found->second;
    if(name=="GdiDeleteSpoolFileHandle"){
        close_reader(reader);
        printing_->readers.erase(found);
        return finish(1);
    }
    if(name=="GdiGetDC")return finish(is_printer_dc(reader.dc)?reader.dc:0);
    if(name=="GdiGetDevmodeForPage"){
        try{
            if(arg(2))memory.check(GuestAddress{arg(2)},unit,Access::Write);
            if(arg(3))memory.check(GuestAddress{arg(3)},unit,Access::Write);
            const auto page=d(1);
            if(const auto error=reader.index_pages(page))return fail(error);
            const auto materialize=[&](unsigned index){
                auto& mode=reader.mode_at(index);
                if(!mode.guest){
                    mode.guest=allocate_heap(memory,mode.length);
                    if(!mode.guest)throw std::bad_alloc{};
                    memory.write(GuestAddress{mode.guest},std::span(*reader.spool).subspan(mode.offset,mode.length));
                }
                return mode.guest;
            };
            const auto current=arg(2)?materialize(page):0;
            const auto previous=arg(3)?materialize(page?page-1:0):0;
            if(arg(2))memory.store(GuestAddress{arg(2)},width,current);
            if(arg(3))memory.store(GuestAddress{arg(3)},width,previous);
            return finish(1);
        }catch(const MemoryFault&){return fail(998);}
        catch(const std::bad_alloc&){return fail(8);}
    }
}
