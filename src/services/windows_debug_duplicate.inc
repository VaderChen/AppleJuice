// DuplicateHandle 的 debug object 分支（同程序）：與 WaitCompletionPacket 相同的存取權繼承與 DUPLICATE_CLOSE_SOURCE 規則。
if(const auto found=debug_object_handles_.find(arg(1));found!=debug_object_handles_.end() && current_process_handle(arg(0)) && (!arg(2) || current_process_handle(arg(2)))){
    const auto id=found->second.first;const bool close=(dword(6)&1U)!=0;
    if(!current_process_handle(arg(0),0x40) || (arg(2) && !current_process_handle(arg(2),0x40)))fail(5);
    else if((dword(6)&~3U) || (!arg(2) && !close) || (arg(2) && !arg(3)))fail(87);
    else if(close && (runtime_.handle_flags[arg(1)]&2U))fail(5);
    else {
        if(arg(2)){
            memory.check(GuestAddress{arg(3)},x86_?4:8,Access::Write);
            const auto access=(dword(6)&2U)?found->second.second:security::mapped_access(dword(4),{0x20001U,0x20002U,0x120000U,0x1f000fU});
            if(access&~found->second.second)fail(5);
            else {const auto copy=runtime_.allocate_wait_handle();debug_object_handles_.emplace(copy,std::pair{id,access});runtime_.handle_flags[copy]=arg(5)?1:0;memory.store(GuestAddress{arg(3)},x86_?32:64,copy);result=1;}
        }else result=1;
        if(close){(void)close_debug_object(memory,arg(1));runtime_.handle_flags.erase(arg(1));}
    }
    arg.return_to(state,result);return std::nullopt;
}
// 保留物件（NtAllocateReserveObject）的同程序複製：規則與 debug object 相同，複製品指向同一物件識別。
if(const auto found=reserve_object_handles_.find(arg(1));found!=reserve_object_handles_.end() && current_process_handle(arg(0)) && (!arg(2) || current_process_handle(arg(2)))){
    const auto [id,granted,kind]=found->second;const bool close=(dword(6)&1U)!=0;
    if(!current_process_handle(arg(0),0x40) || (arg(2) && !current_process_handle(arg(2),0x40)))fail(5);
    else if((dword(6)&~3U) || (!arg(2) && !close) || (arg(2) && !arg(3)))fail(87);
    else if(close && (runtime_.handle_flags[arg(1)]&2U))fail(5);
    else {
        if(arg(2)){
            memory.check(GuestAddress{arg(3)},x86_?4:8,Access::Write);
            const auto access=(dword(6)&2U)?granted:security::mapped_access(dword(4),{0x20001U,0x20002U,0x120000U,0x1f0003U});
            if(access&~granted)fail(5);
            else {const auto copy=runtime_.allocate_wait_handle();reserve_object_handles_.emplace(copy,std::tuple{id,access,kind});runtime_.handle_flags[copy]=arg(5)?1:0;memory.store(GuestAddress{arg(3)},x86_?32:64,copy);result=1;}
        }else result=1;
        if(close){(void)close_reserve_object(arg(1));runtime_.handle_flags.erase(arg(1));}
    }
    arg.return_to(state,result);return std::nullopt;
}
