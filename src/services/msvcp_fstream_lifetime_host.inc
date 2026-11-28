// 檔案串流的普通解構子接收依靜態類別調整過的 this，完整解構子及建構子接收根物件。
if(service.family==msvcp_fstream::deleters[!x86_]){
    const unsigned p=x86_?4:8;
    const auto bits=static_cast<std::uint8_t>(8*p);
    const auto ios=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
    const auto table=memory.load(GuestAddress{ios},bits);
    const auto dll=service.symbol;
    const auto tables=msvcp_fstream::tables(dll);
    const auto match=std::ranges::find_if(tables,[&](const auto& symbol){return builtin_constant_address(dll,symbol).value==table;});
    if(match==tables.end())throw HostCallFault("檔案串流刪除入口的 RTTI 表無效");
    const unsigned version=msvcp_detail::stream_version(dll),units=msvcp_stringbuf::unit_count(version);
    const auto owner=static_cast<msvcp_fstream::Owner>(1+(match-tables.begin())/units);
    const unsigned distance=msvcp_fstream::ios_displacement(owner,false,version,p);
    const auto root=ios-distance;
    const auto stride=distance+msvcp_basic_ios::stride({p,version});
    const auto flags=call(unsigned(!x86_));
    const auto count=(flags&2U)?memory.load(GuestAddress{root-p},bits):1;
    if(count>GuestMemory::maximum_capacity/stride)throw HostCallFault("檔案串流陣列超出客體位址範圍");
    if(count)memory.check(GuestAddress{root},static_cast<std::size_t>(count*stride),Access::Write);
    const auto name="??_D"+match->substr(4,match->size()-7)+(x86_?"QAEXXZ":"QEAAXXZ");
    Operation op;op.service=service;op.kind="fstream_vector";op.object=root;op.count=stride;op.limit=count;op.output=flags;
    op.stream_table=resolve(dll,name).value;
    auto& shared=*msvcp100_;const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
    return resume_msvcp100(state,memory,token,0);
}
if(const auto* entry=msvcp_fstream::find(service.family,service.symbol,x86_)){
    using Op=msvcp_fstream::LifetimeOp;
    const auto& e=*entry->profile;
    const unsigned p=x86_?4U:8U;
    const auto bits=static_cast<std::uint8_t>(8*p);
    const auto arg=[&](unsigned i){return call(i+unsigned(!x86_));};
    const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
    const unsigned offset=msvcp_stringbuf::offset(entry->owner,p);
    const auto vbios=[&](std::uint64_t root){
        const auto vb=memory.load(GuestAddress{root},bits);
        const auto offset_to_ios=static_cast<std::int32_t>(memory.load(GuestAddress{vb+4},32));
        return root+static_cast<std::uint64_t>(static_cast<std::int64_t>(offset_to_ios));
    };
    Operation op;op.service=service;op.file_stream=entry;op.element=e.kind?2:1;op.object=self;op.buffer=self+offset;
    if(entry->op==Op::Complete){
        op.kind="fstream_destroy";op.ios=vbios(self);op.file_ios_alive=true;op.file_buffer_alive=true;
    }else{
        op.kind="fstream_construct";
        const auto last=entry->args-unsigned(!x86_)-1;
        op.owns_virtual_ios=static_cast<std::uint32_t>(arg(last))!=0;
        if(op.owns_virtual_ios){
            const auto bind=[&](bool other,unsigned at){
                const auto name=msvcp_fstream::vbtable_name(entry->owner,other,msvcp_streambuf::unit_codes[e.kind]);
                memory.store(GuestAddress{self+at},bits,builtin_constant_address(e.dll,name).value);
            };
            bind(false,0);if(entry->owner==msvcp_fstream::Owner::Both)bind(true,2*p);
        }
        op.ios=vbios(self);
        if(op.owns_virtual_ios)memory.store(GuestAddress{op.ios},bits,builtin_constant_address(e.dll,msvcp_basic_ios::tables[e.kind]).value);
        if(entry->op==Op::Copy)op.stream_source=memory.load(GuestAddress{arg(0)+offset+msvcp_filebuf::file_offset(e.version,p)},bits);
        if(entry->op==Op::Borrow)op.stream_source=arg(0);
        if(entry->op==Op::Path || entry->op==Op::WidePath){
            op.output=arg(0);op.limit=arg(1);op.count=e.version>=71?arg(2):0x40U;
        }
    }
    auto& shared=*msvcp100_;const auto token=shared.next++;shared.operations.emplace(token,std::move(op));
    return resume_msvcp100(state,memory,token,0);
}
