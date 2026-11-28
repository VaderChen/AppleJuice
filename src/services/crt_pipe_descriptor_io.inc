        else if(const auto h=files_.find(descriptor_file->os_handle);h!=files_.end() && h->second.pipe){
            // 沿用 Win32 的等候、取消與管線配額。單一客體核心也能在讀取等待時執行寫入端。
            try{
                return nested_continuation(state,memory,"CrtPipeIo",
                    [this,service,stream,handle=h->first](GuestState& saved,GuestMemory& mem)->service_callback::Task<std::optional<std::uint32_t>>{
                    const WindowsCall call(saved,mem,service);
                    auto& file=*crt_file(stream);
                    bool reading_queue=false;
                    const auto finish=[&](std::uint64_t value){
                        if(reading_queue){
                            // 客體可改寫下一次要讀的位元組。換行是空槽標記，無法放入表的尾碼保留在內部佇列。
                            unsigned n=0;
                            while(n<file.lowio_lookahead.size() && n<file.bytes.size() && file.bytes[n]!=10){
                                file.lowio_lookahead[n]=file.bytes[n];++n;
                            }
                            file.bytes.erase(file.bytes.begin(),file.bytes.begin()+n);
                        }
                        publish_crt_lowio(mem,file);call.return_to(saved,value);return std::optional<std::uint32_t>{};
                    };
                    const auto fail=[&](std::uint32_t code){
                        file.lowio_error=crt_os_error::mapped(code);crt_os_error::store(mem,runtime_.errno_cell,code);
                        return finish(UINT32_MAX);
                    };
                    const bool write=service.symbol=="_write";
                    const auto buffer=call(1);const auto count=static_cast<std::size_t>(call(2)&UINT32_MAX);
                    file.lowio_error=0;
                    if(write?!file.writable:!file.readable)co_return fail(6);
                    if(!count)co_return finish(0);
                    mem.check(GuestAddress{buffer},count,write?Access::Read:Access::Write);
                    GuestScratch temporary(*this,mem,saved);
                    const auto transferred=temporary.allocate(4);
                    if(!transferred)co_return fail(8);
                    const auto mode=crt_lowio::text_mode(file.lowio_extended);
                    const auto target=resolve("kernel32.dll",write?"WriteFile":"ReadFile").value;
                    if(write){
                        std::uint64_t source=buffer;std::size_t size=count;
                        std::vector<std::uint8_t> input;
                        if(file.text){
                            input.resize(count);mem.read(GuestAddress{buffer},input);
                            const auto encoded=crt_lowio::encode_text(input,mode);
                            size=encoded.size();source=temporary.allocate(size);
                            if(!source)co_return fail(8);
                            mem.write(GuestAddress{source},encoded);
                        }
                        if(!co_await service_callback::call_value(target,{handle,source,size,transferred,0}))co_return fail(last_error_);
                        const auto written=static_cast<std::size_t>(mem.load(GuestAddress{transferred},32));
                        co_return finish(!file.text?written:written==size?count:crt_lowio::written_source(input,mode,written));
                    }
                    if(file.lowio_eof)co_return finish(0);
                    if(file.text && file.lowio_low_surrogate){
                        mem.store(GuestAddress{buffer},16,*file.lowio_low_surrogate);file.lowio_low_surrogate.reset();
                        co_return finish(2);
                    }
                    // 管線無法回捲。bytes 在管線描述元只保存上次已取走而尚未交付的原始尾碼。
                    const auto end_prefix=std::find(file.lowio_lookahead.begin(),file.lowio_lookahead.end(),10);
                    file.bytes.insert(file.bytes.begin(),file.lowio_lookahead.begin(),end_prefix);
                    file.lowio_lookahead.fill(10);
                    reading_queue=true;
                    if(!file.text){
                        if(!file.bytes.empty()){
                            const auto n=std::min(count,file.bytes.size());
                            mem.write(GuestAddress{buffer},std::span(file.bytes).first(n));
                            file.bytes.erase(file.bytes.begin(),file.bytes.begin()+static_cast<std::ptrdiff_t>(n));
                            co_return finish(n);
                        }
                        if(!co_await service_callback::call_value(target,{handle,buffer,count,transferred,0})){
                            if(last_error_==109 || last_error_==38)co_return finish(0);
                            co_return fail(last_error_);
                        }
                        co_return finish(mem.load(GuestAddress{transferred},32));
                    }
                    const auto capacity=std::min<std::size_t>(65536,mode==crt_lowio::TextMode::Utf8?count/2:count);
                    const auto scratch=temporary.allocate(std::max<std::size_t>(capacity,4));
                    if(!scratch)co_return fail(8);
                    bool end=false;
                    for(;;){
                        const auto decoded=crt_lowio::decode_text(file.bytes,mode,count,end);
                        if(decoded.consumed || decoded.error || end){
                            if(mode==crt_lowio::TextMode::Utf8){
                                file.lowio_read_start=UINT64_MAX;
                                file.lowio_utf8_translated=std::any_of(file.bytes.begin(),file.bytes.begin()+static_cast<std::ptrdiff_t>(decoded.consumed),
                                                                     [](std::uint8_t byte){return byte>=0x80;});
                            }
                            if(decoded.eof)file.bytes.clear();
                            else file.bytes.erase(file.bytes.begin(),file.bytes.begin()+static_cast<std::ptrdiff_t>(decoded.consumed));
                            file.lowio_eof=decoded.eof;file.lowio_low_surrogate=decoded.low_surrogate;
                            file.lowio_read_flags=decoded.read_newline?crt_lowio::read_newline:0;
                            if(decoded.error){
                                file.lowio_error=decoded.error;mem.store(GuestAddress{runtime_.errno_cell},32,decoded.error);
                                if(decoded.bytes.empty())co_return finish(UINT32_MAX);
                            }
                            mem.write(GuestAddress{buffer},decoded.bytes);co_return finish(decoded.bytes.size());
                        }
                        const auto needed=decoded.needed>file.bytes.size()?decoded.needed-file.bytes.size():capacity;
                        const auto ok=co_await service_callback::call_value(target,{handle,scratch,needed,transferred,0});
                        if(!ok && last_error_!=109 && last_error_!=38)co_return fail(last_error_);
                        const auto n=static_cast<std::size_t>(mem.load(GuestAddress{transferred},32));
                        end=!ok || !n;
                        if(!end){
                            const auto at=file.bytes.size();file.bytes.resize(at+n);
                            mem.read(GuestAddress{scratch},std::span(file.bytes).subspan(at));
                        }
                    }
                });
            }catch(const service_callback::Suspended&){
                // 同一服務框架恢復時會接回這把描述元鎖，執行緒取消由既有清理流程釋放。
                io_scope.operation.reset();throw;
            }
        }
