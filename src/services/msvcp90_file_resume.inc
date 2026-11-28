if(op.kind.starts_with("file_")){
    const msvcp_filebuf::Layout layout{90,l.p,1};

    const auto crt=[&](std::string_view name,std::vector<std::uint64_t> args,unsigned next,std::uint32_t wide=0,bool result64=false){
        return callback(resolve("crt",name).value,std::move(args),next,false,wide,result64);
    };
    if(op.kind=="file_read" || op.kind=="file_write"){
        const auto file=ptr(op.buffer+l.file_pointer());
        const bool input=op.kind=="file_read";
        if(op.phase || ptr(op.buffer+layout.codecvt())){
            if(returned){
                if(static_cast<std::uint32_t>(value)==UINT32_MAX)return finish(op.count);
                if(input)memory.store(GuestAddress{op.output+op.count},8,value);
                ++op.count;
            }
            if(!file || op.count>=op.limit || op.limit>INT64_MAX)return finish(op.count);
            op.phase=1;
            if(input)return callback(ptr(ptr(op.buffer)+5*l.p),{op.buffer},77);
            return callback(ptr(ptr(op.buffer)+l.p),{op.buffer,memory.load(GuestAddress{op.output+op.count},8)},78);
        }
        if(returned)return finish(value);if(!file || !op.limit || op.limit>INT64_MAX)return finish(0);
        return crt(op.kind=="file_read"?"fread":"fwrite",{op.output,1,op.limit,file},76);
    }
    throw HostCallFault("VC9 檔案串流接續狀態無效");
}
