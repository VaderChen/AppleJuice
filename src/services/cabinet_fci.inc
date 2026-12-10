// cabinet.dll 的 FCI 建立家族（fci.h；匯出與回呼皆為 cdecl）。包含於 invoke_compatibility 開頭，沿用 cabinet_fdi.inc 的回呼方式。
// 來源檔經 GetOpenInfo／讀取／關閉回呼讀入，內容暫存在宿主記憶體；FCIFlushCabinet 時組出單一 CAB，經開啟／寫入／關閉回呼寫出。
// 限制：不分卷（忽略 CCAB 的 cb 與 cbFolderThresh，不呼叫 GetNextCabinet）；不使用暫存檔回呼；不呼叫進度回呼；
// 非零的壓縮型別一律以 MSZIP 編碼（含 Quantum／LZX 要求）；CFDATA 檢查碼填 0（未計算）；不寫保留區。
if(service.family=="cabinet.dll" && (service.symbol=="FCICreate" || service.symbol=="FCIAddFile" || service.symbol=="FCIFlushFolder" || service.symbol=="FCIFlushCabinet" || service.symbol=="FCIDestroy")){
    struct FciFile{std::string name;std::uint32_t size{},offset{};std::uint16_t date{},time{},attributes{};};
    struct FciFolder{bool compressed{};std::vector<std::uint8_t> bytes;std::vector<FciFile> files;};
    struct FciContext{std::uint64_t placed{},open{},read{},write{},close{},error{},cabinet{},user{};std::vector<FciFolder> folders;bool folder_open{};};
    static std::mutex fci_guard;static std::map<std::pair<const WindowsServices*,std::uint64_t>,FciContext> fci_contexts;
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto report=[](GuestMemory& m,std::uint64_t error,std::uint32_t code){if(!error)return;try{m.store(GuestAddress{error},32,code);m.store(GuestAddress{error+4},32,0);m.store(GuestAddress{error+8},32,code?1U:0U);}catch(const MemoryFault&){}};
    if(symbol=="FCICreate"){
        // (perf, pfnfiledest, pfnalloc, pfnfree, pfnopen, pfnread, pfnwrite, pfnclose, pfnseek, pfndelete, pfnfgtt, pccab, pv)
        if(!arg(0) || !arg(1) || !arg(4) || !arg(5) || !arg(6) || !arg(7) || !arg(11)){last_error_=87;return finish(0);}
        const auto handle=allocate_heap(memory,16);if(!handle){report(memory,arg(0),3);last_error_=8;return finish(0);} // FCIERR_ALLOC_FAIL
        {const std::lock_guard lock(fci_guard);fci_contexts[{this,handle}]=FciContext{arg(1),arg(4),arg(5),arg(6),arg(7),arg(0),arg(11),arg(12),{},false};}
        report(memory,arg(0),0);return finish(handle);
    }
    FciContext context; // 只取回呼與指標；資料夾內容留在表中
    {const std::lock_guard lock(fci_guard);const auto found=fci_contexts.find({this,arg(0)});if(found==fci_contexts.end()){last_error_=6;return finish(0);}
        context.placed=found->second.placed;context.open=found->second.open;context.read=found->second.read;context.write=found->second.write;context.close=found->second.close;
        context.error=found->second.error;context.cabinet=found->second.cabinet;context.user=found->second.user;
        if(symbol=="FCIDestroy")fci_contexts.erase(found);else if(symbol=="FCIFlushFolder")found->second.folder_open=false;}
    if(symbol=="FCIDestroy"){(void)free_heap(memory,arg(0),state);return finish(1);}
    if(symbol=="FCIFlushFolder"){report(memory,context.error,0);return finish(1);}
    return nested_continuation(state,memory,"FCI",[this,service,context,report](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);std::vector<std::uint64_t> blocks;
        const auto scratch=[&](std::size_t size)->std::uint64_t{const auto block=allocate_heap(m,std::max<std::size_t>(size,1));if(!block)throw std::bad_alloc{};blocks.push_back(block);return block;};
        const auto ansi=[&](std::string_view value){const auto block=scratch(value.size()+1);std::vector<std::uint8_t> bytes(value.begin(),value.end());bytes.push_back(0);m.write(GuestAddress{block},bytes);return block;};
        const auto key=std::pair{static_cast<const WindowsServices*>(this),call(0)};
        std::uint32_t failure=0;bool succeeded=false;
        try{
            constexpr std::size_t chunk=32768;constexpr std::size_t folder_limit=std::size_t{1}<<30;
            const auto buffer=scratch(chunk),cells=scratch(16); // cells：錯誤碼、日期、時間、屬性
            if(service.symbol=="FCIAddFile"){
                // (hfci, pszSourceFile, pszFileName, fExecute, pfnGetNextCabinet, pfnProgress, pfnGetOpenInfo, typeCompress)
                if(!call(1) || !call(2) || !call(6))failure=1;
                else{
                    m.fill(GuestAddress{cells},0,16);
                    const auto file=co_await service_callback::call(call(6),{call(1),cells+4,cells+8,cells+12,cells,context.user});
                    if(static_cast<std::int32_t>(file)==-1)failure=1; // FCIERR_OPEN_SRC
                    else{
                        std::vector<std::uint8_t> bytes;
                        for(;;){
                            const auto got=static_cast<std::uint32_t>(co_await service_callback::call(context.read,{file,buffer,chunk,cells,context.user}));
                            if(got==0xffffffffU || got>chunk){failure=2;break;} // FCIERR_READ_SRC
                            if(!got)break;if(bytes.size()+got>folder_limit){failure=3;break;}
                            const auto at=bytes.size();bytes.resize(at+got);m.read(GuestAddress{buffer},std::span(bytes).subspan(at,got));
                        }
                        (void)co_await service_callback::call(context.close,{file,cells,context.user});
                        if(!failure){
                            FciFile entry;entry.name=read_ansi(m,call(2),255);entry.size=static_cast<std::uint32_t>(bytes.size());
                            entry.date=static_cast<std::uint16_t>(m.load(GuestAddress{cells+4},16));entry.time=static_cast<std::uint16_t>(m.load(GuestAddress{cells+8},16));
                            entry.attributes=static_cast<std::uint16_t>(m.load(GuestAddress{cells+12},16)|((call(3)&0xffffffffULL)?0x40U:0U));
                            const bool compressed=(call(7)&0xfU)!=0;
                            const std::lock_guard lock(fci_guard);const auto found=fci_contexts.find(key);
                            if(found==fci_contexts.end())failure=3;
                            else{
                                auto& target=found->second;
                                if(!target.folder_open || target.folders.empty() || target.folders.back().compressed!=compressed || target.folders.back().bytes.size()+bytes.size()>folder_limit){
                                    target.folders.push_back(FciFolder{compressed,{},{}});target.folder_open=true;}
                                auto& folder=target.folders.back();entry.offset=static_cast<std::uint32_t>(folder.bytes.size());
                                folder.bytes.insert(folder.bytes.end(),bytes.begin(),bytes.end());folder.files.push_back(std::move(entry));succeeded=true;
                            }
                        }
                    }
                }
            }else{
                // FCIFlushCabinet(hfci, fGetNextCab, pfnGetNextCabinet, pfnProgress)：把累積的資料夾寫成一個 CAB。
                std::vector<FciFolder> folders;
                {const std::lock_guard lock(fci_guard);const auto found=fci_contexts.find(key);if(found!=fci_contexts.end()){folders=std::move(found->second.folders);found->second.folders.clear();found->second.folder_open=false;}}
                std::size_t file_count=0,file_bytes=0;for(const auto& folder:folders){file_count+=folder.files.size();for(const auto& file:folder.files)file_bytes+=16+file.name.size()+1;}
                if(!file_count)succeeded=true; // 沒有待寫的檔案
                else if(folders.size()>0xffff || file_count>0xffff)failure=6;
                else{
                    // CCAB：setID 在 +32、iCab 在 +20、szCab 在 +290、szCabPath 在 +546。
                    const auto set_id=static_cast<std::uint32_t>(m.load(GuestAddress{context.cabinet+32},16)),index=static_cast<std::uint32_t>(m.load(GuestAddress{context.cabinet+20},32));
                    const auto path=read_ansi(m,context.cabinet+546,255)+read_ansi(m,context.cabinet+290,255);
                    std::vector<std::vector<std::uint8_t>> data(folders.size());std::vector<std::uint32_t> block_counts(folders.size());
                    for(std::size_t f=0;f<folders.size() && !failure;++f){
                        const auto& folder=folders[f];auto& out=data[f];
                        for(std::size_t at=0;at<folder.bytes.size();at+=chunk){
                            const auto part=std::min(chunk,folder.bytes.size()-at);std::vector<std::uint8_t> packed;
                            if(folder.compressed){
                                z_stream stream{};if(deflateInit2(&stream,Z_DEFAULT_COMPRESSION,Z_DEFLATED,-15,8,Z_DEFAULT_STRATEGY)!=Z_OK){failure=3;break;}
                                packed.resize(2+deflateBound(&stream,static_cast<uLong>(part)));packed[0]='C';packed[1]='K';
                                stream.next_in=const_cast<Bytef*>(folder.bytes.data()+at);stream.avail_in=static_cast<uInt>(part);stream.next_out=packed.data()+2;stream.avail_out=static_cast<uInt>(packed.size()-2);
                                const auto status=deflate(&stream,Z_FINISH);const auto produced=static_cast<std::size_t>(stream.total_out);deflateEnd(&stream);
                                if(status!=Z_STREAM_END || produced+2>0xffff){failure=3;break;}packed.resize(2+produced);
                            }else packed.assign(folder.bytes.begin()+static_cast<std::ptrdiff_t>(at),folder.bytes.begin()+static_cast<std::ptrdiff_t>(at+part));
                            const auto put16=[&](std::size_t value){out.push_back(static_cast<std::uint8_t>(value));out.push_back(static_cast<std::uint8_t>(value>>8));};
                            out.insert(out.end(),4,0);put16(packed.size());put16(part);out.insert(out.end(),packed.begin(),packed.end());++block_counts[f];
                        }
                        if(block_counts[f]>0xffff)failure=6;
                    }
                    if(!failure){
                        std::vector<std::uint8_t> image;const auto put=[&](std::uint64_t value,unsigned length){for(unsigned i=0;i<length;++i)image.push_back(static_cast<std::uint8_t>(value>>(8*i)));};
                        std::size_t total=36+8*folders.size()+file_bytes;const auto files_at=36+8*folders.size();std::size_t data_at=total;for(const auto& part:data)total+=part.size();
                        if(total>0x7fffffffULL)failure=6;
                        else{
                            image.reserve(total);put(0x4643534dU,4);put(0,4);put(total,4);put(0,4);put(files_at,4);put(0,4);put(3,1);put(1,1);put(folders.size(),2);put(file_count,2);put(0,2);put(set_id,2);put(index,2);
                            for(std::size_t f=0;f<folders.size();++f){put(data_at,4);put(block_counts[f],2);put(folders[f].compressed?1U:0U,2);data_at+=data[f].size();}
                            for(std::size_t f=0;f<folders.size();++f)for(const auto& file:folders[f].files){put(file.size,4);put(file.offset,4);put(f,2);put(file.date,2);put(file.time,2);put(file.attributes,2);image.insert(image.end(),file.name.begin(),file.name.end());image.push_back(0);}
                            for(const auto& part:data)image.insert(image.end(),part.begin(),part.end());
                            // 檔案落點通知：(pccab, pszFile, cbFile, fContinuation, pv)，回 −1 表示使用者中止。
                            for(std::size_t f=0;f<folders.size() && !failure;++f)for(const auto& file:folders[f].files){
                                if(static_cast<std::int32_t>(co_await service_callback::call(context.placed,{context.cabinet,ansi(file.name),file.size,0,context.user}))==-1){failure=7;break;}}
                            if(!failure){
                                m.store(GuestAddress{cells},32,0);
                                const auto target=co_await service_callback::call(context.open,{ansi(path),0x8301,0x180,cells,context.user}); // _O_BINARY|_O_CREAT|_O_TRUNC|_O_WRONLY
                                if(static_cast<std::int32_t>(target)==-1)failure=6; // FCIERR_CAB_FILE
                                else{
                                    for(std::size_t done=0;done<image.size() && !failure;){
                                        const auto part=std::min(chunk,image.size()-done);m.write(GuestAddress{buffer},std::span(image).subspan(done,part));
                                        if(static_cast<std::uint32_t>(co_await service_callback::call(context.write,{target,buffer,part,cells,context.user}))!=part)failure=6;
                                        done+=part;
                                    }
                                    (void)co_await service_callback::call(context.close,{target,cells,context.user});if(!failure)succeeded=true;
                                }
                            }
                        }
                    }
                }
            }
        }catch(const MemoryFault&){failure=3;}catch(const std::bad_alloc&){failure=3;}
        for(const auto block:blocks)(void)free_heap(m,block,s);
        report(m,context.error,succeeded?0U:failure?failure:6U);
        call.return_to(s,succeeded?1U:0U);co_return std::optional<std::uint32_t>{};
    });
}
