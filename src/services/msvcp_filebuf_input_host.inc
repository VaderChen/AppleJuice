// 宿主入口也呼叫同一份客體成員，保留 thiscall 與使用者覆寫的虛擬派送。
const auto* file_transfer=msvcp_filebuf::transfer(service.family,service.symbol,x86_);
const auto* file_attachment=msvcp_filebuf::attachment(service.family,service.symbol,x86_);
const auto* file_lifetime=msvcp_filebuf::lifetime(service.family,service.symbol,x86_);
if(service.family=="internal-msvcp-filebuf" && service.symbol=="Destroy")return invoke_msvcp100(state,memory,service);
const auto* file_stream=msvcp_fstream::find(service.family,service.symbol,x86_);
if(file_stream && !msvcp_fstream::resident(*file_stream))return invoke_msvcp100(state,memory,service);
const auto* stream_member=msvcp_iostream::bound_member(service.family,service.symbol,x86_);
const auto* io_stream=stream_member?stream_member->type:msvcp_iostream::find(service.family,service.symbol,x86_);
if(file_transfer || file_attachment || file_lifetime || file_stream || io_stream){
    const WindowsCall call(state,memory,service);
    const auto self=x86_?state.reg(Gpr::Rcx)&UINT32_MAX:call(0);
    const auto base=io_stream?msvcp_iostream::image_address(x86_):
        file_stream || file_lifetime || (file_attachment && file_attachment->stream)?
            msvcp_filebuf::stream_image_address(x86_):msvcp_classic::image_address(x86_);
    const auto routine=stream_member?stream_member->routine:io_stream?io_stream->routine(service.symbol.starts_with("??1")?
            msvcp_iostream::Destruction::Base:msvcp_iostream::Destruction::Complete):
        file_stream?msvcp_fstream::routine(*file_stream):file_lifetime?file_lifetime->routine:
        file_attachment?file_attachment->routine:msvcp_filebuf::transfer_routine(*file_transfer,service.symbol);
    const auto method=base+runtime_.builtin_images.at(base).export_names.at(routine);
    GuestCallback callback{method,{self}};
    // 此家族的 Win32 fpos<int> 傳值佔六個 DWORD，Win64 由呼叫端提供暫存副本。
    for(unsigned i=unsigned(!x86_);i<service.arguments;++i)callback.arguments.push_back(call(i));
    callback.x86_register_arguments=x86_?1:0;
    return nested_continuation(state,memory,"stream member",
        [service,callback](GuestState& cpu,GuestMemory& guest)->service_callback::Task<std::optional<std::uint32_t>>{
            const auto result=co_await service_callback::call_native(callback);
            WindowsCall(cpu,guest,service).return_to(cpu,result);co_return std::nullopt;
        });
}
if(service.family=="internal-msvcp-filebuf" && service.symbol=="FinishBeforeClose"){
    const WindowsCall call(state,memory,service);
    const auto self=call(0),finish=call(3);
    const auto& e=msvcp_filebuf::initializer(static_cast<unsigned>(call(1)),static_cast<unsigned>(call(2)),x86_);
    const msvcp_filebuf::Layout layout{e.version,x86_?4U:8U,e.kind?2U:1U};
    return nested_continuation(state,memory,"filebuf close",
        [=,this](GuestState& cpu,GuestMemory& guest)->service_callback::Task<std::optional<std::uint32_t>>{
            const msvcp_streambuf::HostMemory mem{guest,static_cast<std::uint8_t>(layout.p*8)};
            // 轉碼 facet 可以從虛擬回呼擲出例外。客體展開時一樣關閉 FILE、解除游標綁定。
            const auto on_unwind=[&]{
                const auto file=mem.pointer(self+layout.file());
                if(file)(void)crt_close_file(cpu,guest,file,true);
                const auto initial=mem.read_unit(builtin_constant_address(e.dll,e.cell).value,4);
                msvcp_filebuf::initialize(mem,self,std::uint64_t{0},2,initial,layout);
            };
            struct Guard {decltype(on_unwind)& cleanup;bool armed=true;~Guard(){if(armed)cleanup();}} guard{on_unwind};
            GuestCallback cb{finish,{self}};cb.x86_register_arguments=x86_?1:0;
            const auto result=co_await service_callback::call_native(std::move(cb));
            guard.armed=false;
            WindowsCall(cpu,guest,service).return_to(cpu,result);co_return std::nullopt;
        });
}
if(service.family=="internal-msvcp-filebuf" && service.symbol=="DecodedPosition"){
    const WindowsCall call(state,memory,service);
    bool found=false;
    if(auto* stream=crt_file(crt_stream(call(1)))){
        auto position=crt_file_position(*stream);
        const auto lock=position.lock();
        const auto& saved=stream->decoded_position;
        if(saved.buffer==call(0) && saved.facet==call(2) && saved.final_state==static_cast<unsigned>(call(3)) &&
           saved.after==memory.load(GuestAddress{call(4)+8},64)){
            memory.store(GuestAddress{call(4)+8},64,saved.before);
            memory.store(GuestAddress{call(4)+16},32,saved.initial_state);
            found=true;
        }
    }
    call.return_to(state,found);return {};
}
if(service.family=="internal-msvcp-filebuf" && service.symbol=="ConvertInput"){
    const WindowsCall call(state,memory,service);
    const auto self=call(0);
    const msvcp_filebuf::Layout layout{static_cast<unsigned>(call(1)),x86_?4U:8U,static_cast<unsigned>(call(2))};
    if((layout.unit!=1 && layout.unit!=2) ||
       (layout.version!=60 && layout.version!=70 && layout.version!=71 && layout.version!=80 && layout.version!=90))
        throw HostCallFault("filebuf 轉碼版面無效");
    return nested_continuation(state,memory,"filebuf convert input",
        [=,this](GuestState& cpu,GuestMemory& guest)->service_callback::Task<std::optional<std::uint32_t>>{
            struct Scratch {
                WindowsServices& owner;GuestState& state;GuestMemory& mem;std::uint64_t address{};
                ~Scratch(){if(address)(void)owner.free_heap(mem,address,state);}
            } scratch{*this,cpu,guest};
            const msvcp_streambuf::HostMemory mem{guest,static_cast<std::uint8_t>(layout.p*8)};
            const auto file=[&]{return mem.pointer(self+layout.file());};
            const auto get=resolve("crt","fgetc").value;
            const auto eof=layout.unit==1?UINT32_MAX:65535U;
            unsigned result=eof;
            const auto initial_file=file();
            CrtFile::DecodedPosition saved{};
            bool track_text_offsets=false;
            std::vector<std::uint64_t> text_offsets;
            if(auto* stream=crt_file(crt_stream(initial_file));stream && stream->native && !stream->standard_handle){
                auto position=crt_file_position(*stream);
                const auto lock=position.lock();
                saved={self,mem.pointer(self+layout.codecvt()),crt_stream_position(guest,*stream),0,
                    mem.read_unit(self+layout.state(),4),0};
                stream->decoded_position={};
                track_text_offsets=stream->text;
            }
            // 每次只讀一個外部位元組。facet 可先消耗狀態前綴，亦可保留前瞻資料。
            std::size_t length=0,capacity=0;
            const unsigned header=3*layout.p;
            while(true){
                if(length==capacity){
                    const auto limit=(x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX)-header;
                    const auto next=capacity>limit/2?limit:capacity?capacity*2:32U;
                    const auto allocation=next>capacity?allocate_heap(guest,header+next):0;
                    if(!allocation){throw_msvc_exception(cpu,guest,service,MsvcExceptionKind::BadAlloc);co_return std::nullopt;}
                    if(scratch.address){
                        mem.move(allocation+header,scratch.address+header,length);
                        (void)free_heap(guest,scratch.address,cpu);
                    }
                    scratch.address=allocation;capacity=next;
                }
                if(track_text_offsets){
                    auto* stream=crt_file(crt_stream(file()));
                    if(file()!=initial_file || !stream)track_text_offsets=false;
                    else{
                        auto position=crt_file_position(*stream);
                        const auto lock=position.lock();
                        text_offsets.push_back(crt_stream_position(guest,*stream));
                    }
                }
                const auto ch=static_cast<unsigned>(co_await service_callback::call_value(get,{file()}));
                if(ch==UINT32_MAX)break;
                const auto data=scratch.address+header,end_cell=scratch.address+layout.p,output=end_cell+layout.p;
                mem.write_unit(data+length++,1,ch);
                mem.put_pointer(scratch.address,data);mem.put_pointer(end_cell,output);
                const auto facet=mem.pointer(self+layout.codecvt());
                GuestCallback convert{mem.pointer(mem.pointer(facet)+4*layout.p),{facet,self+layout.state(),
                    data,data+length,scratch.address,output,output+layout.unit,end_cell}};
                convert.x86_register_arguments=x86_?1:0;
                const unsigned status=static_cast<unsigned>(co_await service_callback::call_native(std::move(convert)));
                std::size_t used=0;
                if(status==3){
                    // noconv 的外部序列就是客體本身的小端序碼元。
                    result=mem.read_unit(data,1);
                    if(layout.unit==2){
                        const auto high=length>1?mem.read_unit(data+1,1):
                            static_cast<unsigned>(co_await service_callback::call_value(get,{file()}));
                        if(high==UINT32_MAX){result=eof;break;}
                        result|=high<<8;
                    }
                    used=std::min<std::size_t>(length,layout.unit);
                }else{
                    if(status>1)break;
                    const auto next=mem.pointer(scratch.address),to=mem.pointer(end_cell);
                    if(next<data || next>data+length || (to!=output && to!=output+layout.unit))break;
                    used=next-data;
                    if(to==output){
                        length-=used;
                        if(length && used)mem.move(data,next,length);
                        if(track_text_offsets && used)text_offsets.erase(text_offsets.begin(),text_offsets.begin()+static_cast<std::ptrdiff_t>(used));
                        continue;
                    }
                    result=mem.read_unit(output,layout.unit);
                }
                if(length>used && track_text_offsets && file()==initial_file){
                    // 文字模式的 CRLF 在 FILE 佔兩個位元組。依未消耗序列的實際位置回復讀取。
                    guest.store(GuestAddress{scratch.address},64,text_offsets.at(used));
                    const auto seek_status=co_await service_callback::call_value(resolve("crt","fsetpos").value,{initial_file,scratch.address});
                    if(static_cast<unsigned>(seek_status))result=eof;
                }else if(length>used){
                    // CRT 的公開 ungetc 僅保證一個碼元；整段前瞻須一起放回同一個 FILE。
                    auto* stream=crt_file(crt_stream(file()));
                    if(!stream || !stream->readable){result=eof;break;}
                    auto position=crt_file_position(*stream);
                    const auto lock=position.lock();
                    std::vector<std::uint8_t> tail(length-used);
                    guest.read(GuestAddress{data+used},tail);
                    stream->pushback.insert(stream->pushback.end(),tail.rbegin(),tail.rend());
                    stream->eof=false;
                    crt_buffer_fields(guest,*stream);
                }
                break;
            }
            if(result!=eof && saved.buffer && initial_file==file() && saved.facet==mem.pointer(self+layout.codecvt())){
                if(auto* stream=crt_file(crt_stream(initial_file))){
                    auto position=crt_file_position(*stream);
                    const auto lock=position.lock();
                    saved.after=crt_stream_position(guest,*stream);
                    saved.final_state=mem.read_unit(self+layout.state(),4);
                    stream->decoded_position=saved;
                }
            }
            WindowsCall(cpu,guest,service).return_to(cpu,result);co_return std::nullopt;
        });
}
if(service.family=="internal-msvcp-filebuf" && service.symbol=="WithOutputBuffer"){
    const WindowsCall call(state,memory,service);
    const auto context=call(0),capacity=call(1);
    const auto base=msvcp_classic::image_address(x86_);
    const auto encode=base+runtime_.builtin_images.at(base).export_names.at("encode_file_bytes");
    return nested_continuation(state,memory,"filebuf output buffer",
        [=,this](GuestState& cpu,GuestMemory& guest)->service_callback::Task<std::optional<std::uint32_t>>{
            const auto address=allocate_heap(guest,capacity);
            std::uint64_t result=0;
            if(address){
                struct Scratch {
                    WindowsServices& owner;GuestState& state;GuestMemory& mem;std::uint64_t address;
                    ~Scratch(){(void)owner.free_heap(mem,address,state);}
                } scratch{*this,cpu,guest,address};
                result=co_await service_callback::call_value(encode,{context,address,capacity});
            }
            WindowsCall(cpu,guest,service).return_to(cpu,result);co_return std::nullopt;
        });
}
