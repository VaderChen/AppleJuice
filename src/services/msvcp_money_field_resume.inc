// 貨幣輸入與輸出共用 locale::id 與預設 facet。暫存字串由操作持有，回呼結束或展開後釋放。
if(op.kind=="money_field"){
    if(op.completed || returned==3)return finish(0);
    const auto ver=op.stream_version;
    const auto modern=msvcp_money::modern(ver);
    const auto type=2*op.number_kind+static_cast<unsigned>(op.numeric_value.value);
    auto* cached=modern?nullptr:&s.lazy_money_punct[msvcp_classic::row(ver)][type];
    const auto& money=s.runtimes[ver==120];
    if(!returned || returned==5){
        const std::string dll="msvcp"+std::to_string(ver)+".dll";
        const auto name=msvcp_money::punct_ids[op.number_kind][op.numeric_value.value];
        const auto cell=builtin_constant_address(dll,name),counter=builtin_constant_address(dll,msvcp_locale_ids::counter);
        if(!cell.value || !counter.value)throw HostCallFault("找不到貨幣標點的 locale::id");
        if(!memory.mapped(cell) || !memory.mapped(counter)){
            std::vector<std::uint64_t> loaded;load_module(memory,u"C:\\Windows\\System32\\"+utf8_to_utf16(dll),0,loaded,{},&state);
        }
        const auto id=ptr(cell.value);
        if(!id)return callback(resolve(dll,x86_?"??Bid@locale@std@@QAEIXZ":"??Bid@locale@std@@QEAA_KXZ").value,{cell.value},5);
        if(!op.money_input){
            const auto source=ptr(op.output),count=ptr(op.output+l.p);
            if(count>GuestMemory::maximum_capacity/op.element){op.allocation_failure=true;return finish(0);}
            std::uint64_t digits=source;
            if(count && !op.input_value){
                op.numeric_allocations.reserve(1);
                digits=allocate_heap(memory,count*op.element);
                if(!digits){op.allocation_failure=true;return finish(0);}
                op.numeric_allocations.push_back(digits);
                memory.move(GuestAddress{digits},GuestAddress{source},count*op.element);
            }
            put(op.output+3*l.p,digits);
        }
        const auto loc=op.ios+msvcp_ios::Layout{l.p,ver}.locale();
        op.stream_argument=ver==60?loc:ptr(loc);
        const auto imp=op.stream_argument?ptr(op.stream_argument+(ver==140?l.p:0)):0;
        const auto facet_at=[&](std::uint64_t entry){
            return entry && id<ptr(entry+3*l.p)?ptr(ptr(entry+2*l.p)+id*l.p):std::uint64_t{};
        };
        const auto& classic=s.classic[msvcp_classic::row(ver)];
        const auto global=modern?money.global14:ptr(classic.current);
        const auto source=imp?imp:global;
        const bool transparent=memory.load(GuestAddress{source+4*l.p+4},8)!=0;
        op.numeric_punct=facet_at(source);
        if(!op.numeric_punct && transparent && global && source!=global)op.numeric_punct=facet_at(global);
        if(!op.numeric_punct){
            if(ver==60 && imp!=ptr(classic.cell) && !(transparent && global==ptr(classic.cell)))
                return callback(host_service_stub("x64arm.msvc","ThrowFieldBadCast").value,{},4,false);
            op.numeric_punct=cached?*cached:0;
            if(!op.numeric_punct){
                const unsigned size=ver==60?7*l.p+16:l.p;
                op.scratch=allocate_heap(memory,size);
                if(!op.scratch){op.allocation_failure=true;return finish(0);}
                memory.fill(GuestAddress{op.scratch},0,size);
                const auto image=msvcp_numeric_lifetime::image_address(x86_);
                const auto& exports=runtime_.builtin_images.at(image).export_names;
                if(modern)return callback(image+exports.at("modern_mp_create"),
                    {ver,op.number_kind,money.money_tables[type],op.numeric_value.value,ptr(source+4*l.p+8),1,op.scratch},1,false);
                const auto suffix=std::to_string(ver)+"_"+std::to_string(type);
                if(ver==60)return callback(image+exports.at("mp_refs"+suffix),{op.scratch,1},1);
                std::vector<std::uint64_t> args{op.scratch};
                if(ver==90)args.push_back(op.stream_argument);
                return callback(image+exports.at("mp_cat"+suffix),std::move(args),1,false);
            }
        }
    }else if(returned==1){
        const auto created=ver==60?std::exchange(op.scratch,0):ptr(op.scratch);
        if(!created){op.allocation_failure=true;return finish(0);}
        if(modern){
            op.money_temporary=created;
            op.numeric_punct=created;
        }else{
            if(!*cached){put(created+l.p,1);*cached=created;}
            op.numeric_punct=*cached;
            if(created!=*cached)return callback(ptr(ptr(created)),{created,1},2);
        }
    }
    const auto image=msvcp_numeric_lifetime::money_image_address(x86_);
    const auto target=runtime_.builtin_images.at(image).export_names.at(op.money_input?(op.element==1?"read_money8":"read_money16"):(op.element==1?"format_money8":"format_money16"));
    return callback(image+target,{op.output,op.numeric_punct},3,false);
}
