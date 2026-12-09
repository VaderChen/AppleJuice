// cabinet.dll 的 FDI 解壓家族（fdi.h；匯出與回呼皆為 cdecl）。包含於 invoke_compatibility 開頭。
// 檔案讀寫、通知全部經呼叫端提供的回呼；解碼沿用 cabinet_archive.hpp（未壓縮與 MSZIP）。
// 限制：Quantum／LZX 回 FDIERROR_BAD_COMPR_TYPE；跨卷檔案不續接下一卷（接自上一卷者以 fdintPARTIAL_FILE 通知，接往下一卷者回 FDIERROR_CABINET_NOT_FOUND）；不呼叫解密回呼。
if(service.family=="cabinet.dll" && (service.symbol=="FDICreate" || service.symbol=="FDIIsCabinet" || service.symbol=="FDICopy" || service.symbol=="FDIDestroy")){
    struct FdiContext{std::uint64_t open{},read{},write{},close{},seek{},error{};};
    static std::mutex fdi_guard;static std::map<std::pair<const WindowsServices*,std::uint64_t>,FdiContext> fdi_contexts;
    const WindowsCall arg(state,memory,service);const auto& symbol=service.symbol;
    const auto finish=[&](std::uint64_t value){arg.return_to(state,value);return std::optional<std::uint32_t>{};};
    const auto report=[](GuestMemory& m,std::uint64_t error,std::uint32_t code){if(!error)return;try{m.store(GuestAddress{error},32,code);m.store(GuestAddress{error+4},32,0);m.store(GuestAddress{error+8},32,code?1U:0U);}catch(const MemoryFault&){}};
    if(symbol=="FDICreate"){
        // (pfnalloc, pfnfree, pfnopen, pfnread, pfnwrite, pfnclose, pfnseek, cpuType, perf)
        if(!arg(0) || !arg(1) || !arg(2) || !arg(3) || !arg(4) || !arg(5) || !arg(6)){last_error_=87;return finish(0);}
        const auto handle=allocate_heap(memory,16);if(!handle){report(memory,arg(8),5);last_error_=8;return finish(0);} // FDIERROR_ALLOC_FAIL
        {const std::lock_guard lock(fdi_guard);fdi_contexts[{this,handle}]=FdiContext{arg(2),arg(3),arg(4),arg(5),arg(6),arg(8)};}
        report(memory,arg(8),0);return finish(handle);
    }
    FdiContext context;
    {const std::lock_guard lock(fdi_guard);const auto found=fdi_contexts.find({this,arg(0)});if(found==fdi_contexts.end()){last_error_=6;return finish(0);}context=found->second;
        if(symbol=="FDIDestroy")fdi_contexts.erase(found);}
    if(symbol=="FDIDestroy"){(void)free_heap(memory,arg(0),state);return finish(1);}
    return nested_continuation(state,memory,"FDI",[this,service,context,report](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const unsigned width=x86_?4U:8U;const auto word=static_cast<std::uint8_t>(width*8);const auto mask=x86_?0xffffffffULL:~0ULL;
        std::vector<std::uint64_t> blocks;
        const auto scratch=[&](std::size_t size)->std::uint64_t{const auto block=allocate_heap(m,std::max<std::size_t>(size,1));if(!block)throw std::bad_alloc{};blocks.push_back(block);return block;};
        const auto ansi=[&](std::string_view value){const auto block=scratch(value.size()+1);std::vector<std::uint8_t> bytes(value.begin(),value.end());bytes.push_back(0);m.write(GuestAddress{block},bytes);return block;};
        std::uint32_t failure=0;bool succeeded=false;
        try{
            constexpr std::size_t chunk=65536;const auto buffer=scratch(chunk);
            if(service.symbol=="FDIIsCabinet"){
                // (hfdi, hf, pfdici)：從檔案目前位置讀取 CFHEADER。
                if(!call(2)){failure=2;}
                else{
                    const auto got=static_cast<std::uint32_t>(co_await service_callback::call(context.read,{call(1),buffer,36}));
                    std::array<std::uint8_t,36> header{};if(got==36)m.read(GuestAddress{buffer},header);
                    const auto u16=[&](std::size_t at){return static_cast<std::uint32_t>(header[at]|(header[at+1]<<8));};
                    if(got!=36 || !cabinet::is_cabinet(header))failure=2; // FDIERROR_NOT_A_CABINET
                    else if(header[25]!=1 || header[24]!=3)failure=3; // FDIERROR_UNKNOWN_CABINET_VERSION
                    else{
                        const auto info=call(2);m.check(GuestAddress{info},24,Access::Write);const auto flags=u16(30);
                        m.store(GuestAddress{info},32,u16(8)|(u16(10)<<16));m.store(GuestAddress{info+4},16,u16(26));m.store(GuestAddress{info+6},16,u16(28));
                        m.store(GuestAddress{info+8},16,u16(32));m.store(GuestAddress{info+10},16,u16(34));
                        m.store(GuestAddress{info+12},32,flags&4U?1U:0U);m.store(GuestAddress{info+16},32,flags&1U?1U:0U);m.store(GuestAddress{info+20},32,flags&2U?1U:0U);
                        succeeded=true;
                    }
                }
            }else{
                // FDICopy(hfdi, pszCabinet, pszCabPath, flags, pfnfdin, pfnfdid, pvUser)
                const auto notify=call(4),user=call(6);
                const auto name=call(1)?read_ansi(m,call(1),1024):std::string{},directory=call(2)?read_ansi(m,call(2),1024):std::string{};
                if(!notify || name.empty())failure=1;
                std::vector<std::uint8_t> image;
                if(!failure){
                    const auto file=co_await service_callback::call(context.open,{ansi(directory+name),0x8000,0x180});
                    if((file&mask)==mask)failure=1; // FDIERROR_CABINET_NOT_FOUND
                    else{
                        for(;;){
                            const auto got=static_cast<std::uint32_t>(co_await service_callback::call(context.read,{file,buffer,chunk}));
                            if(!got || got==0xffffffffU || got>chunk)break;
                            const auto old=image.size();if(old+got>(1ULL<<30)){failure=4;break;}image.resize(old+got);m.read(GuestAddress{buffer},std::span(image).subspan(old));
                            if(got<chunk)break;
                        }
                        (void)co_await service_callback::call(context.close,{file});
                    }
                }
                std::optional<cabinet::Archive> archive;
                if(!failure){if(!cabinet::is_cabinet(image))failure=2;else if(image[25]!=1 || image[24]!=3)failure=3;else if(!(archive=cabinet::parse(image)))failure=4;}
                if(!failure){
                    const unsigned record_size=x86_?40U:64U,handle_at=5*width,date_at=6*width;const auto record=scratch(record_size);
                    const auto fill=[&](std::uint32_t size,std::uint64_t first,std::uint64_t second,std::uint64_t third,std::uint64_t handle,const cabinet::File* entry){
                        m.fill(GuestAddress{record},0,record_size);m.store(GuestAddress{record},32,size);m.store(GuestAddress{record+width},word,first);m.store(GuestAddress{record+2*width},word,second);
                        m.store(GuestAddress{record+3*width},word,third);m.store(GuestAddress{record+4*width},word,user);m.store(GuestAddress{record+handle_at},word,handle);
                        if(entry){m.store(GuestAddress{record+date_at},16,entry->date);m.store(GuestAddress{record+date_at+2},16,entry->time);m.store(GuestAddress{record+date_at+4},16,entry->attributes);m.store(GuestAddress{record+date_at+10},16,entry->folder);}
                        m.store(GuestAddress{record+date_at+6},16,archive->set_id);m.store(GuestAddress{record+date_at+8},16,archive->index);
                    };
                    // fdintCABINET_INFO 0：psz1 下一卷名稱、psz2 下一張磁碟、psz3 CAB 所在路徑。
                    fill(0,ansi(archive->next_cabinet),ansi(archive->next_disk),ansi(directory),0,nullptr);
                    if(((co_await service_callback::call(notify,{0,record}))&mask)==mask)failure=11; // FDIERROR_USER_ABORT
                    std::map<std::uint16_t,cabinet::Data> folders;
                    for(std::size_t index=0;!failure && index<archive->files.size();++index){
                        const auto& entry=archive->files[index];const auto file_name=ansi(entry.name);
                        if(entry.folder==0xfffdU || entry.folder==0xffffU){
                            // fdintPARTIAL_FILE 1：接自上一卷的檔案，本卷不解壓。
                            fill(0,file_name,ansi(archive->previous_cabinet),ansi(archive->previous_disk),0,&entry);
                            if(((co_await service_callback::call(notify,{1,record}))&mask)==mask)failure=11;
                            continue;
                        }
                        // fdintCOPY_FILE 2：回 0 略過、-1 中止，其餘為輸出檔案的 handle。
                        fill(entry.size,file_name,0,0,0,&entry);
                        const auto target=(co_await service_callback::call(notify,{2,record}))&mask;
                        if(target==mask){failure=11;break;}if(!target)continue;
                        std::uint32_t problem=0;
                        if(entry.folder==0xfffeU)problem=1; // 接往下一卷：無法取得下一卷
                        else{
                            auto found=folders.find(entry.folder);
                            if(found==folders.end())found=folders.emplace(entry.folder,cabinet::folder_data(image,*archive,entry.folder)).first;
                            const auto& data=found->second;
                            if(data.error)problem=data.error==50?6U:4U; // ERROR_NOT_SUPPORTED → FDIERROR_BAD_COMPR_TYPE，其餘 FDIERROR_CORRUPT_CABINET
                            else if(std::size_t{entry.offset}+entry.size>data.bytes.size())problem=4;
                            else for(std::size_t done=0;done<entry.size && !problem;){
                                const auto part=std::min<std::size_t>(chunk,entry.size-done);m.write(GuestAddress{buffer},std::span(data.bytes).subspan(entry.offset+done,part));
                                if(static_cast<std::uint32_t>(co_await service_callback::call(context.write,{target,buffer,part}))!=part)problem=8; // FDIERROR_TARGET_FILE
                                done+=part;
                            }
                        }
                        if(problem){(void)co_await service_callback::call(context.close,{target});failure=problem;break;}
                        // fdintCLOSE_FILE_INFO 3：由通知回呼關閉檔案並設定日期與屬性；cb 為「解壓後執行」旗標（_A_EXEC 0x40）。
                        fill(entry.attributes&0x40U?1U:0U,file_name,0,0,target,&entry);
                        if(!((co_await service_callback::call(notify,{3,record}))&mask))failure=11;
                    }
                    if(!failure)succeeded=true;
                }
            }
        }catch(const MemoryFault&){failure=4;}catch(const std::bad_alloc&){failure=5;}
        for(const auto block:blocks)(void)free_heap(m,block,s);
        report(m,context.error,succeeded?0U:failure?failure:4U);
        call.return_to(s,succeeded?1U:0U);co_return std::optional<std::uint32_t>{};
    });
}
