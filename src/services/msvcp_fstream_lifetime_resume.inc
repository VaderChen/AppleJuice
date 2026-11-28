if(op.kind=="fstream_vector"){
    if(op.limit)return callback(op.stream_table,{op.object+(--op.limit)*op.count},1);
    if((op.output&3U) && !free_heap(memory,op.object-((op.output&2U)?l.p:0),state))throw HostCallFault("檔案串流陣列刪除位址無效");
    return finish(op.object);
}
if(op.file_stream){
    using Op=msvcp_fstream::LifetimeOp;
    const auto& entry=*op.file_stream;const auto& e=*entry.profile;
    const auto file="?$basic_filebuf@"+e.traits+"std@@";
    if(op.kind=="fstream_construct"){
        if(!returned){
            const auto ctor="??0"+file+(x86_?"QAE@PAU_iobuf@@@Z":"QEAA@PEAU_iobuf@@@Z");
            return callback(resolve(e.dll,ctor).value,{op.buffer,op.stream_source},1);
        }
        if(returned==1){
            op.file_buffer_alive=true;op.file_ios_alive=op.owns_virtual_ios;
            if(entry.owner!=msvcp_fstream::Owner::Output)put(op.object+l.p,0);
            const auto init=msvcp_basic_ios::name(msvcp_basic_ios::Method::Init,e.kind,x86_);
            return callback(resolve(e.dll,init).value,{op.ios,op.buffer,0},2);
        }
        if(returned==2){
            put(op.ios,builtin_constant_address(e.dll,"??_7"+msvcp_fstream::scope(entry.owner,e)+"6B@").value);
            if(entry.op==Op::Path || entry.op==Op::WidePath){
                const auto wide=entry.op==Op::WidePath;
                const auto suffix=std::string(x86_?"QAEXPB":"QEAAXPEB")+(wide?"_W":"D")+(e.version>=71?"HH@Z":"H@Z");
                const auto name="?open@"+msvcp_fstream::scope(entry.owner,e)+suffix;
                std::vector<std::uint64_t> args{op.object,op.output,op.limit};
                if(e.version>=71)args.push_back(op.count);
                return callback(resolve(e.dll,name).value,std::move(args),3);
            }
        }
        return finish(op.object);
    }
    if(op.file_buffer_alive){
        op.file_buffer_alive=false;
        const auto destroy="??1"+file+(x86_?"UAE@XZ":"UEAA@XZ");
        return callback(resolve(e.dll,destroy).value,{op.buffer},4);
    }
    if(op.file_ios_alive){
        op.file_ios_alive=false;
        const auto destroy=msvcp_basic_ios::name(msvcp_basic_ios::Method::Destroy,e.kind,x86_);
        return callback(resolve(e.dll,destroy).value,{op.ios},5);
    }
    return finish(0);
}
