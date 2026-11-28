// VC9 窄字元的區塊讀寫沿用共用 CRT。
if(l.legacy && (method=="FileXsgetn" || method=="FileXsgetnSafe" || method=="FileXsputn")){
    Operation op;op.service=service;op.element=1;op.buffer=object;
    op.kind=method=="FileXsputn"?"file_write":"file_read";op.output=a(0);op.limit=a(method=="FileXsgetnSafe"?2:1);
    if(l.stream_bits()==32)op.limit=static_cast<std::uint64_t>(static_cast<std::int64_t>(static_cast<std::int32_t>(op.limit)));
    if(method=="FileXsgetnSafe" && op.limit<=INT64_MAX && op.limit>a(1)){
        if(a(1) && a(0))memory.fill(GuestAddress{a(0)},0,static_cast<std::size_t>(a(1)));
        memory.store(GuestAddress{runtime_.errno_cell},32,34);if(current_invalid_parameter_handler()){start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::Return,0);return {};}
        return done(0);
    }
    const auto token=s.next++;s.operations.emplace(token,std::move(op));return resume_msvcp100(state,memory,token,0);
}
