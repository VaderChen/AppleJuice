    if(const auto* entry=msvcp_tr2_files::file_binding(service.family,symbol,x86_)){
        using msvcp_tr2_files::Operation;
        const auto kernel=[&](std::string_view name,std::initializer_list<std::uint64_t> args){
            return nested_service(state,memory,"kernel32.dll",name,args);
        };
        const bool vc14=entry->version==140;
        const auto file_type=[&](std::uint32_t attributes)->std::uint32_t{
            if(!vc14)return attributes&0x10?3:2;
            if(attributes&0x10)return 2;
            return attributes&0x7ba7?1:8;
        };
        const auto invalid_handle=x86_?static_cast<std::uint64_t>(UINT32_MAX):UINT64_MAX;
        const auto path=arg(0);
        std::uint64_t result=0;
        bool wide_result=false;
        switch(entry->operation){
        case Operation::Equivalent:{
            const auto open=[&](std::uint64_t address){
                return kernel(entry->wide?"CreateFileW":"CreateFileA",{address,0,7,0,3,vc14?0x02000000U:0U,0});
            };
            const auto first=open(path),second=open(arg(1));
            if(first==invalid_handle || second==invalid_handle)result=first==second?UINT32_MAX:0;
            else {
                const auto a=file_handle_information(first),b=file_handle_information(second);
                result=a.error || b.error?UINT32_MAX:(a.metadata.device==b.metadata.device && a.metadata.id==b.metadata.id);
            }
            if(first!=invalid_handle)(void)kernel("CloseHandle",{first});
            if(second!=invalid_handle)(void)kernel("CloseHandle",{second});
            break;
        }
        case Operation::LinkTarget:{
            const auto input=arg(1);
            std::u16string name;
            if(input){
                const auto link=filesystem_.reparse(utf16_to_utf8(read_utf16(memory,GuestAddress{input},32767)));
                if(!link.error && (link.kind==1 || link.kind==2))name=utf8_to_utf16(link.target);
            }
            if(name.size()>=260){last_error_=122;name.clear();}
            memory.write(GuestAddress{path},utf16_bytes(name));result=path;
            break;
        }
        case Operation::TempDirectory:{
            const auto length=kernel("GetTempPathW",{260,path});
            if(path && (!length || length>=260))memory.write(GuestAddress{path},utf16_bytes(u"."));
            result=path;
            break;
        }
        case Operation::Resize:case Operation::HardLinkCount:{
            const bool resize=entry->operation==Operation::Resize;
            wide_result=!resize;
            GuestScratch temporary(*this,memory,state);
            const auto info=resize?temporary.allocate(8):0;
            if(resize && !info){last_error_=8;result=8;break;}
            if(resize)memory.store(GuestAddress{info},64,arg(1));
            const auto handle=kernel("CreateFileW",{path,resize?0x40000000U:0x80U,7,0,3,resize?0U:0x02000000U,0});
            if(handle==invalid_handle){result=resize?last_error_:UINT64_MAX;break;}
            if(resize){
                if(!kernel("SetFileInformationByHandle",{handle,6,info,8}))result=last_error_;
            }else{
                const auto file=file_handle_information(handle);
                result=file.error?UINT64_MAX:file.metadata.links;
            }
            (void)kernel("CloseHandle",{handle});
            break;
        }
        case Operation::ChangeMode:{
            const auto attributes=static_cast<std::uint32_t>(kernel("GetFileAttributesW",{path}));
            if(attributes==UINT32_MAX){result=UINT32_MAX;break;}
            const auto wanted=arg(1)&0222?attributes&~1U:attributes|1U;
            if(wanted!=attributes && !kernel("SetFileAttributesW",{path,wanted}))result=UINT32_MAX;
            break;
        }
        case Operation::Status:{
            auto attributes=UINT32_MAX;
            if(path)attributes=static_cast<std::uint32_t>(kernel(entry->wide?"GetFileAttributesW":"GetFileAttributesA",{path}));
            const auto error=attributes!=UINT32_MAX?0U:path?last_error_:87U;
            if(!error){
                result=file_type(attributes);
                if(vc14){if(arg(1))memory.store(GuestAddress{arg(1)},32,attributes&1?0555:0777);}
                else memory.store(GuestAddress{arg(1)},32,0);
            }else{
                const bool missing=error==2 || error==3 || error==53 || error==123 || error==161 || (vc14 && (error==15 || error==87));
                result=vc14?(missing?UINT32_MAX:8U):(missing?1U:0U);
                if(!vc14)memory.store(GuestAddress{arg(1)},32,missing?0:error);
            }
            break;
        }
        case Operation::Space:{
            const auto output=arg(0);
            // space_info 由呼叫端配置，三個 ULARGE_INTEGER 依 capacity、free、available 排列。
            memory.check(GuestAddress{output},24,Access::Write);
            if(!arg(1) || !kernel(entry->wide?"GetDiskFreeSpaceExW":"GetDiskFreeSpaceExA",{arg(1),output+16,output,output+8}))
                for(unsigned i=0;i<3;++i)memory.store(GuestAddress{output+i*8},64,vc14?UINT64_MAX:0);
            result=output;
            break;
        }
        case Operation::CloseDirectory:
            (void)kernel("FindClose",{path});
            break;
        case Operation::OpenDirectory:case Operation::ReadDirectory:{
            const auto output=arg(0);
            const bool opening=entry->operation==Operation::OpenDirectory;
            const auto input=arg(1),type=arg(opening?3:2);
            const std::uint8_t width=entry->wide?16:8;
            const auto err=opening?arg(2):0;
            if(opening)memory.check(GuestAddress{err},4,Access::Write);
            memory.check(GuestAddress{output},width/8,Access::Write);
            DirectorySearch first;
            DirectorySearch* search=nullptr;
            std::uint32_t error=0;
            if(opening){
                std::u16string directory;
                if(input)try{
                    directory=entry->wide?read_utf16(memory,GuestAddress{input},vc14?32767:257):ansi_to_utf16(read_ansi(memory,input,4*260));
                }catch(const std::invalid_argument&){error=161;}
                if(error || !input || (vc14?directory.empty():directory.size()>257))error=161;
                else if(runtime_.directory_searches.size()>=1024){last_error_=8;error=161;}
                else {
                    // Win32 和 TR2 游標共用沙箱目錄快照；空目錄是成功的列舉結尾。
                    auto listing=filesystem_.list(directory.empty()?"/":utf16_to_utf8(directory));
                    if(listing.error){last_error_=listing.error;error=161;}
                    else {first.entries=std::move(listing.entries);search=&first;}
                }
                memory.store(GuestAddress{err},32,error);
            }else{
                result=output;
                auto found=runtime_.directory_searches.find(input);
                if(found!=runtime_.directory_searches.end() && !found->second.streams && !found->second.names)search=&found->second;
                else last_error_=6;
            }
            if(error){memory.store(GuestAddress{output},width,0);break;}
            memory.check(GuestAddress{type},4,Access::Write);
            if(!search || search->cursor>=search->entries.size()){
                memory.store(GuestAddress{output},width,0);memory.store(GuestAddress{type},32,vc14?8:0);
                if(search)last_error_=18;
                break;
            }
            const auto& item=search->entries[search->cursor];
            const auto name=utf8_to_utf16(item.name);
            std::vector<std::uint8_t> bytes;
            if(entry->wide)bytes=utf16_bytes(name);
            else {const auto text=utf16_to_ansi(name);bytes.assign(text.begin(),text.end());bytes.push_back(0);}
            if(bytes.size()>260U*(width/8)){
                last_error_=122;memory.store(GuestAddress{output},width,0);
            }else memory.write(GuestAddress{output},bytes);
            memory.store(GuestAddress{type},32,file_type(item.metadata.attributes));
            ++search->cursor;
            if(opening){
                result=runtime_.allocate_wait_handle();
                runtime_.directory_searches.emplace(result,std::move(first));
            }
            break;
        }
        case Operation::MakeDirectory:
            if(!path){last_error_=3;result=UINT32_MAX;}
            else if(kernel(entry->wide?"CreateDirectoryW":"CreateDirectoryA",{path,0}))result=1;
            else result=last_error_==183?0:UINT32_MAX;
            break;
        case Operation::RemoveDirectory:
            if(!path)last_error_=3;
            else result=kernel(entry->wide?"RemoveDirectoryW":"RemoveDirectoryA",{path})!=0;
            break;
        case Operation::Unlink:
            if(!path){last_error_=3;result=last_error_;}
            else if(!kernel(entry->wide?"DeleteFileW":"DeleteFileA",{path}))result=last_error_;
            break;
        case Operation::Copy:case Operation::Rename:case Operation::HardLink:case Operation::Symlink:{
            const auto destination=arg(1);
            if(!path || !destination){
                result=87;
                // 寬字元 rename 直接查來源；來源不存在時，先回報來源錯誤。
                if(entry->wide && entry->operation==Operation::Rename){
                    if(!path)result=last_error_=3;
                    else if(kernel("GetFileAttributesW",{path})==UINT32_MAX)result=last_error_;
                }
                break;
            }
            bool success;
            if(entry->operation==Operation::Copy)
                success=kernel(entry->wide?"CopyFileW":"CopyFileA",{path,destination,!vc14 && static_cast<std::uint8_t>(arg(2))!=0});
            else if(entry->operation==Operation::Rename)
                success=kernel(entry->wide?"MoveFileExW":"MoveFileExA",{path,destination,2});
            else{
                const auto name=entry->operation==Operation::HardLink?
                    (entry->wide?"CreateHardLinkW":"CreateHardLinkA"):(entry->wide?"CreateSymbolicLinkW":"CreateSymbolicLinkA");
                success=kernel(name,{destination,path,0});
            }
            result=success?0:last_error_;
            break;
        }
        case Operation::GetDirectory:
            if(vc14){
                if(path){
                    memory.store(GuestAddress{path},16,0);
                    result=nested_service(state,memory,"crt","_wgetcwd",{path,260})!=0;
                }
            }else if(kernel(entry->wide?"GetCurrentDirectoryW":"GetCurrentDirectoryA",{260,path}))result=path;
            break;
        case Operation::SetDirectory:
            if(vc14 && path)result=nested_service(state,memory,"crt","_wchdir",{path})==0;
            else result=kernel(entry->wide?"SetCurrentDirectoryW":"SetCurrentDirectoryA",{path})!=0;
            break;
        case Operation::FileSize:{
            wide_result=true;result=vc14?UINT64_MAX:0;
            GuestScratch temporary(*this,memory,state);
            const auto data=temporary.allocate(36);
            if(!data){last_error_=8;break;}
            if(kernel(entry->wide?"GetFileAttributesExW":"GetFileAttributesExA",{path,0,data}))
                result=(memory.load(GuestAddress{data+28},32)<<32)|memory.load(GuestAddress{data+32},32);
            break;
        }
        case Operation::GetTime:
        case Operation::SetTime:{
            constexpr std::int64_t epoch=116444736000000000, ticks_per_second=10000000;
            const bool write=entry->operation==Operation::SetTime;
            wide_result=!write;
            result=vc14 && !write?UINT64_MAX:0;
            GuestScratch temporary(*this,memory,state);
            const auto stamp=temporary.allocate(8);
            if(!stamp){last_error_=8;break;}
            if(vc14 && !write){
                const auto data=temporary.allocate(36);
                if(!data){last_error_=8;break;}
                if(kernel("GetFileAttributesExW",{path,0,data}))result=memory.load(GuestAddress{data+20},64)-epoch;
                break;
            }
            if(write){
                const auto ticks=static_cast<__int128>(std::bit_cast<std::int64_t>(arg(1)))*(vc14?1:ticks_per_second)+epoch;
                if(ticks<0 || ticks>INT64_MAX){last_error_=87;break;}
                memory.store(GuestAddress{stamp},64,static_cast<std::uint64_t>(ticks));
            }
            const auto handle=kernel(entry->wide?"CreateFileW":"CreateFileA",{path,write?0x100U:0U,7,0,3,0x02000000,0});
            if(handle==invalid_handle)break;
            if(write)result=kernel("SetFileTime",{handle,0,0,stamp}) && vc14;
            else if(kernel("GetFileTime",{handle,0,0,stamp})){
                const auto ticks=static_cast<__int128>(memory.load(GuestAddress{stamp},64));
                result=static_cast<std::uint64_t>((ticks-epoch)/ticks_per_second);
            }
            (void)kernel("CloseHandle",{handle});
            break;
        }
        }
        arg.return_to(state,result,wide_result);return {};
    }
