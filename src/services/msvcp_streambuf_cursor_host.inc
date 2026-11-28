// 與常駐客體共用欄位、指標運算與符號延伸，宿主備援經 GuestMemory 保留存取故障。
if(const auto* cursor_entry=msvcp_streambuf::binding(service.symbol)){
    using namespace msvcp_streambuf;
    const unsigned ver=msvcp_detail::stream_version(service.family);
    if(!supports(*cursor_entry,ver,x86_))throw HostCallFault("streambuf 游標入口的 ABI 不符");
    const HostMemory access{memory,static_cast<std::uint8_t>(x86_?32:64)};
    const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
    const Cursor<HostMemory> cursor{access,self,{x86_?4U:8U,has_lock(ver)},cursor_entry->width};
    const auto param=[&](unsigned i){return call(i+(x86_?0U:1U));};
    const auto op=cursor_entry->op;
    std::uint64_t result=0;
    switch(op){
    case Op::GetFirst:case Op::PutFirst:result=cursor.first(op==Op::PutFirst);break;
    case Op::GetNext:case Op::PutNext:result=cursor.next(op==Op::PutNext);break;
    case Op::GetEnd:case Op::PutEnd:result=cursor.end(op==Op::PutEnd);break;
    case Op::GetBump:case Op::PutBump:
        cursor.advance(op==Op::PutBump,std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(param(0))),false);break;
    case Op::GetInc:case Op::PutInc:result=cursor.advance(op==Op::PutInc,1,false);break;
    case Op::GetDec:case Op::GetPreInc:result=cursor.advance(false,op==Op::GetDec?-1:1,true);break;
    case Op::GetAvailable:case Op::PutAvailable:
        result=static_cast<std::uint64_t>(static_cast<std::int64_t>(cursor.available(op==Op::PutAvailable)));
        if(x86_ && cursor_entry->wide_count)state.reg(Gpr::Rdx)=static_cast<std::uint32_t>(result>>32);
        break;
    case Op::SetPut:cursor.set(true,param(0),param(0),param(1));break;
    case Op::SetGet:case Op::SetPutNext:cursor.set(op==Op::SetPutNext,param(0),param(1),param(2));break;
    case Op::Reset:cursor.reset();break;
    case Op::Bind:
        cursor.bind(false,param(0),param(1),param(2));cursor.bind(true,param(3),param(4),param(5));break;
    }
    call.return_to(state,result);return std::nullopt;
}
