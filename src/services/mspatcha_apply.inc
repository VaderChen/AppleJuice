// mspatcha.dll（patchapi.h）的套用、測試與簽章入口，包含於 windows_compatibility.cpp 的 invoke_compatibility。解碼與核對在 mspatch_pa19.hpp。
// - 全部入口在服務續行中執行：檔案經 kernel32（CreateFile、以唯讀對映讀取，不移動呼叫端 handle 的檔案指標）、進度回呼
//   PATCH_PROGRESS_CALLBACK(Context, CurrentPosition, MaximumPosition) 在解碼前與每個 LZXD 區塊之後呼叫，回傳 FALSE 取消（ERROR_CANCELLED）。
// - Test* 入口只解析檔頭、比對舊檔與檢查是否需要套用（可用只有檔頭的修補檔）；APPLY_OPTION_TEST_ONLY 完整解碼與核對但不輸出。
// - ApplyPatchToFileByBuffers 的 *NewFileBuffer 為 NULL 時以 VirtualAlloc 配置（呼叫端以 VirtualFree 釋放）；新檔時間只有檔頭帶時間時才填入。
// - 檔名入口先完整解碼，成功後才以 CREATE_ALWAYS 建立新檔（寫入失敗時刪除）；handle 入口成功後從開頭寫入並截短。
// - GetFilePatchSignatureByBuffer 的緩衝區可寫：忽略與保留區段在緩衝區中清為 0（與正規化後的內容相同）。
// - 成功時 GetLastError 為 0；失敗時為 ERROR_PATCH_* 或 Win32 錯誤。
if(service.family=="mspatcha.dll"){
    return nested_continuation(state,memory,"mspatcha",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
        const WindowsCall call(s,m,service);const auto name=service.symbol;
        const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        const std::uint64_t mask=x86_?0xffffffffULL:~0ULL,invalid_handle=mask;
        const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(call(i));};
        std::vector<std::uint64_t> blocks;
        struct Release {WindowsServices& self;GuestMemory& memory;GuestState& guest;std::vector<std::uint64_t>& owned;~Release(){for(const auto block:owned)(void)self.free_heap(memory,block,guest);}} release{*this,m,s,blocks};
        const auto scratch=[&](std::size_t size)->std::uint64_t{const auto block=allocate_heap(m,std::max<std::size_t>(size,1));if(!block)throw std::bad_alloc{};blocks.push_back(block);return block;};
        // 開檔之後不再配置暫存區（配置失敗的例外會略過 CloseHandle／DeleteFile）：檔案大小、寫入計數與檔案時間共用一塊 16 位元組。
        const auto cells=scratch(16),size_at=cells,written=cells,time_at=cells+8;
        const auto api=[&](std::string_view dll,std::string_view symbol,std::vector<std::uint64_t> arguments)->service_callback::Task<std::uint64_t>{
            co_return co_await service_callback::call_value(resolve(dll,symbol).value,std::move(arguments));};
        const auto last_error=[&]()->service_callback::Task<std::uint32_t>{co_return static_cast<std::uint32_t>(co_await api("kernel32.dll","GetLastError",{}));};
        const auto finish=[&](std::uint32_t error){last_error_=error;call.return_to(s,error?0U:1U);return std::optional<std::uint32_t>{};};
        constexpr std::uint32_t invalid_parameter=87,insufficient_buffer=122,cancelled=1223,too_large=223,write_fault=29;
        // GENERIC_READ、FILE_SHARE_READ、OPEN_EXISTING。
        const auto open_read=[&](std::uint64_t path,bool wide)->service_callback::Task<std::uint64_t>{
            co_return (co_await api("kernel32.dll",wide?"CreateFileW":"CreateFileA",{path,0x80000000ULL,1,0,3,0x80,0}))&mask;};
        // 整個檔案：GetFileSizeEx 後以 PAGE_READONLY 對映讀出（空檔案不對映）。回傳 Win32 錯誤。
        const auto read_handle=[&](std::uint64_t handle,std::vector<std::uint8_t>& out)->service_callback::Task<std::uint32_t>{
            out.clear();
            if(!(co_await api("kernel32.dll","GetFileSizeEx",{handle,size_at})&0xffffffffULL))co_return co_await last_error();
            const auto size=m.load(GuestAddress{size_at},64);
            if(size>UINT32_MAX)co_return too_large;if(!size)co_return 0;
            const auto mapping=(co_await api("kernel32.dll","CreateFileMappingW",{handle,0,2,0,0,0}))&mask;if(!mapping)co_return co_await last_error();
            std::uint32_t error=0;
            const auto view=(co_await api("kernel32.dll","MapViewOfFile",{mapping,4,0,0,0}))&mask;
            if(!view)error=co_await last_error();
            else {
                try{out.resize(static_cast<std::size_t>(size));m.read(GuestAddress{view},out);}catch(const MemoryFault&){error=30;}catch(const std::bad_alloc&){error=8;} // ERROR_READ_FAULT
                (void)co_await api("kernel32.dll","UnmapViewOfFile",{view});
            }
            (void)co_await api("kernel32.dll","CloseHandle",{mapping});
            co_return error;};
        const auto read_path=[&](std::uint64_t path,bool wide,std::vector<std::uint8_t>& out)->service_callback::Task<std::uint32_t>{
            const auto handle=co_await open_read(path,wide);if(handle==invalid_handle)co_return co_await last_error();
            const auto error=co_await read_handle(handle,out);(void)co_await api("kernel32.dll","CloseHandle",{handle});co_return error;};
        // 從目前檔案指標寫入全部內容；buffer 由呼叫端在開檔前以 write_buffer 配置（每次最多 1 MiB）。
        const auto write_chunk=[](std::size_t total){return std::min<std::size_t>(total,std::size_t{1}<<20);};
        const auto write_buffer=[&](std::size_t total){return scratch(write_chunk(total));};
        const auto write_handle=[&](std::uint64_t handle,std::uint64_t buffer,std::span<const std::uint8_t> bytes)->service_callback::Task<std::uint32_t>{
            const auto chunk=write_chunk(bytes.size());
            for(std::size_t at=0;at<bytes.size();){
                const auto n=std::min(chunk,bytes.size()-at);m.write(GuestAddress{buffer},bytes.subspan(at,n));
                if(!(co_await api("kernel32.dll","WriteFile",{handle,buffer,n,written,0})&0xffffffffULL))co_return co_await last_error();
                if(m.load(GuestAddress{written},32)!=n)co_return write_fault;
                at+=n;
            }
            co_return 0;};
        // 建立時間與最後寫入時間（與 Windows 相同不改存取時間）；檔頭沒有時間時不呼叫。
        const auto set_time=[&](std::uint64_t handle,const pa19::Header& header)->service_callback::Task<std::uint32_t>{
            const auto time=pa19::file_time(header);if(!time)co_return 0;
            m.store(GuestAddress{time_at},64,time);
            if(!(co_await api("kernel32.dll","SetFileTime",{handle,time_at,0,time_at})&0xffffffffULL))co_return co_await last_error();
            co_return 0;};
        const auto parse=[&](std::span<const std::uint8_t> patch,pa19::Header& header)->std::uint32_t{
            try{header=pa19::parse(patch);}catch(const pa19::Failure& failure){return failure.code;}return 0;};
        // 選定舊檔、檢查並（非 header_test 時）逐區塊解碼；成功時 output 為新檔內容。
        const auto apply=[&](std::span<const std::uint8_t> patch,const pa19::Header& header,std::span<const std::uint8_t> old,std::uint32_t flags,bool header_test,
                             std::uint64_t callback,std::uint64_t context,std::vector<std::uint8_t>& output)->service_callback::Task<std::uint32_t>{
            std::uint32_t error=0;std::size_t index=0;
            try{index=pa19::select(header,old);}catch(const pa19::Failure& failure){error=failure.code;}
            if(error)co_return error;
            if(const auto checked=pa19::precheck(header,index,flags))co_return checked;
            if(header_test)co_return 0;
            std::unique_ptr<pa19::Application> application;
            try{application=std::make_unique<pa19::Application>(patch,header,index,old);}catch(const pa19::Failure& failure){error=failure.code;}
            if(error)co_return error;
            const auto maximum=static_cast<std::uint32_t>(header.new_size);
            const auto progress=[&](std::uint32_t current)->service_callback::Task<bool>{
                if(!callback)co_return true;co_return (co_await service_callback::call_value(callback,{context,current,maximum})&0xffffffffULL)!=0;};
            if(application->decodes() && maximum && !co_await progress(0))co_return cancelled;
            for(;;){
                bool more=false;
                try{more=application->step();}catch(const pa19::Failure& failure){error=failure.code;}
                if(error)co_return error;
                if(!more)break;
                if(!co_await progress(application->produced()))co_return cancelled;
            }
            try{output=application->finish(flags);}catch(const pa19::Failure& failure){error=failure.code;}
            co_return error;};
        std::uint32_t failure=0;
        try{
            if(name=="ApplyPatchToFileByBuffers" || name=="TestApplyPatchToFileByBuffers"){
                // (PatchFileMapped, PatchFileSize, OldFileMapped, OldFileSize, NewFileBuffer, NewFileBufferSize, NewFileActualSize, NewFileTime,
                //  ApplyOptionFlags, ProgressCallback, CallbackContext)；Test 版為 (Patch, PatchSize, Old, OldSize, NewFileSize, ApplyOptionFlags)。
                const bool test=name.starts_with("Test");const auto flags=u32(test?5:8);const auto out_pointer=test?0:call(4);
                if((flags&~pa19::apply_valid) || !call(0) || (!test && !out_pointer && !(flags&pa19::apply_test_only)))co_return finish(invalid_parameter);
                std::vector<std::uint8_t> patch(u32(1)),old(call(2)?u32(3):0U);
                if(!patch.empty())m.read(GuestAddress{call(0)},patch);if(!old.empty())m.read(GuestAddress{call(2)},old);
                pa19::Header header;if(const auto error=parse(patch,header))co_return finish(error);
                if(const auto size_out=call(test?4:6)){m.check(GuestAddress{size_out},4,Access::Write);m.store(GuestAddress{size_out},32,header.new_size);}
                std::uint64_t target=0;
                if(out_pointer){target=m.load(GuestAddress{out_pointer},bits);if(target && u32(5)<header.new_size)co_return finish(insufficient_buffer);}
                std::vector<std::uint8_t> output;
                if(const auto error=co_await apply(patch,header,old,flags,test,test?0:call(9),test?0:call(10),output))co_return finish(error);
                if(test || (flags&pa19::apply_test_only))co_return finish(0);
                if(!target){
                    target=(co_await api("kernel32.dll","VirtualAlloc",{0,std::max<std::uint64_t>(output.size(),1),0x3000,4}))&mask; // MEM_COMMIT|MEM_RESERVE、PAGE_READWRITE
                    if(!target)co_return finish(co_await last_error());
                    m.store(GuestAddress{out_pointer},bits,target);
                }
                if(!output.empty())m.write(GuestAddress{target},output);
                if(call(7)){m.check(GuestAddress{call(7)},8,Access::Write);m.store(GuestAddress{call(7)},64,pa19::file_time(header));}
                co_return finish(0);
            }
            if(name=="ApplyPatchToFileA" || name=="ApplyPatchToFileW" || name=="ApplyPatchToFileExA" || name=="ApplyPatchToFileExW" ||
               name=="TestApplyPatchToFileA" || name=="TestApplyPatchToFileW"){
                // (PatchFileName, OldFileName, NewFileName, ApplyOptionFlags[, ProgressCallback, CallbackContext])；Test 版為 (Patch, Old, ApplyOptionFlags)。
                // OldFileName 為 NULL 表示修補檔是對空白檔案建立的。
                const bool test=name.starts_with("Test"),wide=name.ends_with('W'),extended=name.starts_with("ApplyPatchToFileEx");
                const auto flags=u32(test?2:3);const auto new_name=test?0:call(2);
                if((flags&~pa19::apply_valid) || !call(0) || (!test && !new_name))co_return finish(invalid_parameter);
                std::vector<std::uint8_t> patch,old;
                if(const auto error=co_await read_path(call(0),wide,patch))co_return finish(error);
                if(call(1))if(const auto error=co_await read_path(call(1),wide,old))co_return finish(error);
                pa19::Header header;if(const auto error=parse(patch,header))co_return finish(error);
                std::vector<std::uint8_t> output;
                if(const auto error=co_await apply(patch,header,old,flags,test,extended?call(4):0,extended?call(5):0,output))co_return finish(error);
                if(test || (flags&pa19::apply_test_only))co_return finish(0);
                // GENERIC_WRITE、不共用、CREATE_ALWAYS。
                const auto buffer=write_buffer(output.size());
                const auto handle=(co_await api("kernel32.dll",wide?"CreateFileW":"CreateFileA",{new_name,0x40000000ULL,0,0,2,0x80,0}))&mask;
                if(handle==invalid_handle)co_return finish(co_await last_error());
                auto error=co_await write_handle(handle,buffer,output);
                if(!error)error=co_await set_time(handle,header);
                (void)co_await api("kernel32.dll","CloseHandle",{handle});
                if(error)(void)co_await api("kernel32.dll",wide?"DeleteFileW":"DeleteFileA",{new_name});
                co_return finish(error);
            }
            if(name=="ApplyPatchToFileByHandles" || name=="ApplyPatchToFileByHandlesEx" || name=="TestApplyPatchToFileByHandles"){
                // (PatchFileHandle, OldFileHandle, NewFileHandle, ApplyOptionFlags[, ProgressCallback, CallbackContext])；Test 版為 (Patch, Old, ApplyOptionFlags)。
                // OldFileHandle 為 INVALID_HANDLE_VALUE 表示空白舊檔。
                const bool test=name.starts_with("Test"),extended=name.ends_with("Ex");
                const auto flags=u32(test?2:3);const auto patch_handle=call(0)&mask,old_handle=call(1)&mask,new_handle=test?0:(call(2)&mask);
                if(flags&~pa19::apply_valid)co_return finish(invalid_parameter);
                if(!patch_handle || patch_handle==invalid_handle || (!test && !(flags&pa19::apply_test_only) && (!new_handle || new_handle==invalid_handle)))co_return finish(6); // ERROR_INVALID_HANDLE
                std::vector<std::uint8_t> patch,old;
                if(const auto error=co_await read_handle(patch_handle,patch))co_return finish(error);
                if(old_handle!=invalid_handle)if(const auto error=co_await read_handle(old_handle,old))co_return finish(error);
                pa19::Header header;if(const auto error=parse(patch,header))co_return finish(error);
                std::vector<std::uint8_t> output;
                if(const auto error=co_await apply(patch,header,old,flags,test,extended?call(4):0,extended?call(5):0,output))co_return finish(error);
                if(test || (flags&pa19::apply_test_only))co_return finish(0);
                // SetFilePointer(…, FILE_BEGIN) 失敗回 INVALID_SET_FILE_POINTER；之後寫入並截短到新檔大小。
                if((co_await api("kernel32.dll","SetFilePointer",{new_handle,0,0,0})&0xffffffffULL)==0xffffffffULL)
                    if(const auto error=co_await last_error())co_return finish(error);
                if(const auto error=co_await write_handle(new_handle,write_buffer(output.size()),output))co_return finish(error);
                if(!(co_await api("kernel32.dll","SetEndOfFile",{new_handle})&0xffffffffULL))co_return finish(co_await last_error());
                co_return finish(co_await set_time(new_handle,header));
            }
            if(name=="GetFilePatchSignatureA" || name=="GetFilePatchSignatureW" || name=="GetFilePatchSignatureByHandle" || name=="GetFilePatchSignatureByBuffer"){
                // (File, OptionFlags, OptionData, IgnoreRangeCount, IgnoreRangeArray, RetainRangeCount, RetainRangeArray, SignatureBufferSize, SignatureBuffer)；
                // ByBuffer 版的第一、二個引數是 (FileBufferWritable, FileSize)。PATCH_OPTION_SIGNATURE_MD5 選 MD5，否則 CRC-32。
                // PATCH_IGNORE_RANGE {OffsetInOldFile, LengthInBytes}、PATCH_RETAIN_RANGE {OffsetInOldFile, LengthInBytes, OffsetInNewFile}。
                const bool by_buffer=name.ends_with("ByBuffer"),wide=name.ends_with('W');const unsigned o=by_buffer?1U:0U;
                const auto flags=u32(1+o),ignore_count=u32(3+o),retain_count=u32(5+o),buffer_size=u32(7+o);
                const auto ignore_at=call(4+o),retain_at=call(6+o),buffer=call(8+o);
                if((flags&~(pa19::option_valid|pa19::option_signature_md5)) || (ignore_count && !ignore_at) || (retain_count && !retain_at) || !buffer ||
                   ignore_count>0x100000U || retain_count>0x100000U || (!by_buffer && !call(0)))co_return finish(invalid_parameter);
                std::vector<std::pair<std::uint64_t,std::uint64_t>> zero;
                for(std::uint32_t i=0;i<ignore_count;++i)zero.emplace_back(m.load(GuestAddress{ignore_at+i*8ULL},32),m.load(GuestAddress{ignore_at+i*8ULL+4},32));
                for(std::uint32_t i=0;i<retain_count;++i)zero.emplace_back(m.load(GuestAddress{retain_at+i*12ULL},32),m.load(GuestAddress{retain_at+i*12ULL+4},32));
                std::vector<std::uint8_t> file;
                if(by_buffer){
                    file.resize(u32(1));if(!file.empty()){if(!call(0))co_return finish(invalid_parameter);m.read(GuestAddress{call(0)},file);}
                }else if(name=="GetFilePatchSignatureByHandle"){
                    const auto handle=call(0)&mask;if(handle==invalid_handle)co_return finish(6);
                    if(const auto error=co_await read_handle(handle,file))co_return finish(error);
                }else if(const auto error=co_await read_path(call(0),wide,file))co_return finish(error);
                const auto text=pa19::signature(file,(flags&pa19::option_signature_md5)!=0,zero);
                const auto needed=(text.size()+1)*(wide?2U:1U);if(buffer_size<needed)co_return finish(insufficient_buffer);
                std::vector<std::uint8_t> bytes;for(const auto c:text){bytes.push_back(static_cast<std::uint8_t>(c));if(wide)bytes.push_back(0);}
                bytes.push_back(0);if(wide)bytes.push_back(0);
                m.write(GuestAddress{buffer},bytes);
                // 可寫緩衝區：與 Windows 相同保存正規化後的內容（忽略與保留區段為 0）。
                if(by_buffer)for(const auto& [offset,length]:zero)if(offset<file.size())m.fill(GuestAddress{call(0)+offset},0,static_cast<std::size_t>(std::min<std::uint64_t>(length,file.size()-offset)));
                co_return finish(0);
            }
            failure=invalid_parameter;
        }catch(const MemoryFault&){failure=invalid_parameter;}catch(const std::bad_alloc&){failure=8;}
        co_return finish(failure);
    });
}
