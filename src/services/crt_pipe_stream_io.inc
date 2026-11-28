// FILE 的區塊、字元及行輸入輸出沿用低階描述元的文字轉換、等待與取消。
// 保留 FILE 自身的 pushback、元素計數與使用者設定的緩衝區。
constexpr std::array pipe_stream_calls{"fread","fwrite","getc","fgetc","getchar","fgets","putc","fputc","fputs","fflush","fclose","fgetwc","fgetws","fputwc","fputws","_filbuf","_flsbuf"};
if(tracked_stream && std::find(pipe_stream_calls.begin(),pipe_stream_calls.end(),symbol)!=pipe_stream_calls.end()){
    const auto* stream_file=crt_file(tracked_stream);
    const auto handle=stream_file?files_.find(stream_file->os_handle):files_.end();
    if(handle!=files_.end() && handle->second.pipe){
        const bool closing=symbol=="fclose";
        try{
            auto operation_result=nested_continuation(state,memory,"CrtPipeStream",
                [this,service,tracked_stream,symbol](GuestState& saved,GuestMemory& mem)->service_callback::Task<std::optional<std::uint32_t>>{
                const WindowsCall call(saved,mem,service);
                auto& file=*crt_file(tracked_stream);
                import_crt_buffer(mem,file,x86_,runtime_base_.value+0x800);
                auto& buffer=file.buffer;
                using Direction=CrtFile::Buffer::Direction;
                const auto finish=[&](std::uint64_t value){
                    crt_buffer_fields(mem,file);call.return_to(saved,value);return std::optional<std::uint32_t>{};
                };
                // 寬字元也走同一個 FILE 緩衝與可等待的 fread／fwrite。ANSI 文字流按客體 locale 轉碼，
                // 二進位或 Unicode 文字流的 UTF-16 單位則由 lowio 承接。
                if(symbol=="fgetwc" || symbol=="fgetws" || symbol=="fputwc" || symbol=="fputws"){
                    const bool input=symbol=="fgetwc" || symbol=="fgetws";
                    const bool line=symbol=="fgetws" || symbol=="fputws";
                    const auto failure=input && line?0U:0xffffU;
                    const bool ansi=file.text && crt_lowio::text_mode(file.lowio_extended)==crt_lowio::TextMode::Ansi;
                    const auto& locale=current_crt_locale(saved,mem).categories[2];
                    const auto page=locale.codepage;
                    const auto max_bytes=std::clamp<std::size_t>(locale.maximum_character_bytes,1,8);
                    GuestScratch scratch(*this,mem,saved);
                    const auto unit=scratch.allocate(2);
                    const auto fail=[&](std::uint32_t code){
                        file.error=true;mem.store(GuestAddress{runtime_.errno_cell},32,code);return finish(failure);
                    };
                    if(input?!file.readable:!file.writable)co_return fail(9);
                    if(!unit)co_return fail(12);
                    if(input){
                        const auto read=resolve("ucrtbase.dll","fread").value;
                        const auto target=line?call(0):unit;
                        const auto capacity=line?static_cast<std::int32_t>(call(1)):2;
                        if(!target || capacity<=0)co_return finish(failure);
                        if(capacity>1048576)throw HostCallFault("fgetws 請求超過上限");
                        std::size_t used=0;
                        while(used<static_cast<std::size_t>(capacity-1)){
                            std::uint32_t character=0;
                            if(ansi){
                                CrtDecodedCharacter decoded;
                                std::array<std::uint8_t,8> bytes{};
                                std::size_t n=0;
                                while(n<max_bytes){
                                    if(!co_await service_callback::call_value(read,{unit,1,1,tracked_stream}))break;
                                    bytes[n++]=static_cast<std::uint8_t>(mem.load(GuestAddress{unit},8));
                                    decoded=windows_crt_decode(std::span(bytes).first(n),page);
                                    if(decoded.status!=CrtDecodedCharacter::Status::Partial)break;
                                }
                                if(!n)break;
                                if(decoded.status!=CrtDecodedCharacter::Status::Complete || decoded.character>0xffffU)co_return fail(42);
                                character=decoded.character;
                            }else{
                                if(!co_await service_callback::call_value(read,{unit,2,1,tracked_stream}))break;
                                character=static_cast<std::uint32_t>(mem.load(GuestAddress{unit},16));
                            }
                            if(!line)co_return finish(character);
                            mem.store(GuestAddress{target+used*2},16,character);++used;
                            if(character=='\n')break;
                        }
                        if(!line || (!used && capacity!=1))co_return finish(failure);
                        mem.store(GuestAddress{target+used*2},16,0);co_return finish(target);
                    }
                    const auto value=call(0);
                    const auto text=line?read_utf16(mem,GuestAddress{value}):std::u16string(1,static_cast<char16_t>(value));
                    auto source=line?value:unit;
                    auto bytes=text.size()*2;
                    if(ansi){
                        const auto encoded=windows_crt_encode(text,page);
                        if(!encoded)co_return fail(42);
                        bytes=encoded->size();
                        if(bytes){
                            source=scratch.allocate(bytes);if(!source)co_return fail(12);
                            mem.write(GuestAddress{source},*encoded);
                        }
                    }else if(!line)mem.store(GuestAddress{unit},16,value);
                    if(bytes && co_await service_callback::call_value(resolve("ucrtbase.dll","fwrite").value,{source,1,bytes,tracked_stream})!=bytes)co_return finish(failure);
                    co_return finish(line?0:value&0xffffU);
                }
                const bool flush=symbol=="fflush" || symbol=="fclose";
                const bool block=symbol=="fread" || symbol=="fwrite";
                const bool line=symbol=="fgets" || symbol=="fputs";
                const bool reading=symbol=="_filbuf" || symbol=="fread" || symbol=="fgets" || symbol=="fgetc" || symbol=="getc" || symbol=="getchar";
                const auto failure=block || symbol=="fgets"?0U:UINT32_MAX;
                const auto descriptor=file.descriptor;
                const auto read_service=resolve("ucrtbase.dll","_read").value;
                const auto write_service=resolve("ucrtbase.dll","_write").value;
                const auto drain=[&]()->service_callback::Task<bool>{
                    while(buffer.direction==Direction::Write && buffer.used){
                        const auto count=std::min(buffer.used,65536U);
                        const auto n=static_cast<std::uint32_t>(co_await service_callback::call_value(write_service,{descriptor,buffer.address,count}));
                        if(!n || n>count){file.error=true;co_return false;}
                        buffer.used-=n;
                        if(buffer.used)mem.move(GuestAddress{buffer.address},GuestAddress{buffer.address+n},buffer.used);
                    }
                    co_return true;
                };
                if(flush){
                    const bool ok=co_await drain();
                    if(ok){
                        buffer.used=buffer.cursor=buffer.visible_end=0;
                        buffer.direction=Direction::None;
                        file.pushback.clear();file.has_read=false;
                    }
                    co_return finish(ok?0:UINT32_MAX);
                }
                if(reading?!file.readable:!file.writable){
                    file.error=true;mem.store(GuestAddress{runtime_.errno_cell},32,9);co_return finish(failure);
                }
                const bool boundary=symbol=="_filbuf" || symbol=="_flsbuf";
                if(boundary){
                    if(!buffer.capacity && !buffer.unbuffered){
                        buffer.address=allocate_heap(mem,4096);
                        if(buffer.address){buffer.capacity=4096;buffer.owned=true;}
                        else buffer.unbuffered=true;
                    }
                    if(reading && buffer.direction==Direction::Read && file.pushback.empty() && buffer.cursor<buffer.visible_end)
                        buffer.cursor=buffer.used;
                    if(!reading && buffer.direction==Direction::Write && !co_await drain())co_return finish(UINT32_MAX);
                }
                const auto width=block?call(1):1;
                const auto count=block?call(2):symbol=="fputs"?read_ansi(mem,call(0)).size():1;
                if(width && count>output_limit/width)throw HostCallFault("CRT 管線單次傳輸超過上限");
                std::size_t total=width*count;
                if(symbol=="fgets"){
                    const auto capacity=static_cast<std::int32_t>(call(1));
                    if(capacity<=0 || !call(0))co_return finish(0);
                    total=static_cast<std::size_t>(capacity-1);
                }
                GuestScratch scratch(*this,mem,saved);
                const auto data=block || line?call(0):scratch.allocate(1);
                if(!data){file.error=true;mem.store(GuestAddress{runtime_.errno_cell},32,12);co_return finish(failure);}
                mem.check(GuestAddress{data},total+(symbol=="fgets"),reading?Access::Write:Access::Read);
                std::size_t done=0;
                if(reading){
                    while(done<total){
                        if(!file.pushback.empty()){
                            mem.store(GuestAddress{data+done},8,file.pushback.back());file.pushback.pop_back();++done;
                        }else{
                            if(file.eof)break;
                            const auto needed=std::min<std::size_t>(total-done,65536);
                            if(buffer.capacity && (buffer.direction!=Direction::Read || buffer.cursor==buffer.used)){
                                const auto limit=std::min(buffer.capacity,65536U);
                                const auto got=static_cast<std::uint32_t>(co_await service_callback::call_value(read_service,{descriptor,buffer.address,limit}));
                                buffer.direction=Direction::Read;buffer.used=buffer.cursor=0;
                                if(got>limit){file.error=true;break;}
                                if(!got){file.eof=true;break;}
                                buffer.used=got;
                            }
                            if(buffer.capacity){
                                const auto n=std::min<std::size_t>(line?1:needed,buffer.used-buffer.cursor);
                                mem.move(GuestAddress{data+done},GuestAddress{buffer.address+buffer.cursor},n);
                                buffer.cursor+=static_cast<std::uint32_t>(n);done+=n;
                            }else{
                                auto n=line?1:needed;
                                const bool unicode=file.text && crt_lowio::text_mode(file.lowio_extended)!=crt_lowio::TextMode::Ansi;
                                if(unicode && n==1){
                                    const auto pair=scratch.allocate(2);
                                    if(!pair){file.error=true;mem.store(GuestAddress{runtime_.errno_cell},32,12);break;}
                                    const auto units=static_cast<std::uint32_t>(co_await service_callback::call_value(read_service,{descriptor,pair,2}));
                                    if(units>2){file.error=true;break;}
                                    if(!units){file.eof=true;break;}
                                    mem.store(GuestAddress{data+done++},8,mem.load(GuestAddress{pair},8));
                                    if(units==2)file.pushback.push_back(static_cast<std::uint8_t>(mem.load(GuestAddress{pair+1},8)));
                                    continue;
                                }
                                if(unicode)n&=~std::size_t{1};
                                const auto got=static_cast<std::uint32_t>(co_await service_callback::call_value(read_service,{descriptor,data+done,n}));
                                if(got>n){file.error=true;break;}
                                if(!got){file.eof=true;break;}
                                done+=got;
                            }
                        }
                        if(line && mem.load(GuestAddress{data+done-1},8)==10)break;
                    }
                    if(done)file.has_read=true;
                    if(block)co_return finish(done/width);
                    if(line){
                        if(!done && total)co_return finish(0);
                        mem.store(GuestAddress{data+done},8,0);co_return finish(data);
                    }
                    if(boundary && done && buffer.unbuffered){
                        const auto fields=crt_field_address(file,x86_,runtime_base_.value+0x800);
                        const auto cell=fields+crt_file_layout(x86_).character;
                        const auto value=mem.load(GuestAddress{data},8);
                        buffer.direction=Direction::Read;
                        auto completed=finish(value);
                        mem.store(GuestAddress{cell},8,value);mem.store(GuestAddress{fields},x86_?32:64,cell+1);
                        co_return completed;
                    }
                    co_return finish(done?mem.load(GuestAddress{data},8):UINT32_MAX);
                }
                if(!block && !line)mem.store(GuestAddress{data},8,call(0));
                while(done<total){
                    if(buffer.capacity){
                        buffer.direction=Direction::Write;
                        const auto n=std::min<std::size_t>(total-done,buffer.capacity-buffer.used);
                        mem.move(GuestAddress{buffer.address+buffer.used},GuestAddress{data+done},n);
                        buffer.used+=static_cast<std::uint32_t>(n);done+=n;
                        if(buffer.used==buffer.capacity && !co_await drain())break;
                    }else{
                        const auto n=std::min<std::size_t>(total-done,65536);
                        const auto got=static_cast<std::uint32_t>(co_await service_callback::call_value(write_service,{descriptor,data+done,n}));
                        if(!got || got>n){file.error=true;break;}
                        done+=got;
                    }
                }
                if(block)co_return finish(done/width);
                co_return finish(done!=total?UINT32_MAX:line?0:call(0)&255U);
            });
            if(closing){
                const auto drained=state.reg(Gpr::Rax)==0;
                const auto closed=crt_close_file(state,memory,tracked_stream,false);
                state.reg(Gpr::Rax)=drained && closed?0:UINT32_MAX;
            }
            return operation_result;
        }catch(const service_callback::Suspended&){io_scope.operation.reset();throw;}
    }
}
