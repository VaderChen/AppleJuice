// 由 windows_dbghelp.cpp 的 invoke_dbghelp 引入（windows_imagehlp_tools.inc 之後）：imagehlp 改寫映像檔的工具。
// 檔案一律經 kernel32（CreateFileW／ReadFile／WriteFile／SetEndOfFile）存取，沿用沙箱的路徑、分享與存取檢查；PE 解析在宿主的檔案副本上進行。
// - ReBaseImage／ReBaseImage64：依基底重定位表（ABSOLUTE、HIGH、LOW、HIGHLOW、HIGHADJ、DIR64）把映像搬到新基底，改寫 ImageBase、
//   指定的 TimeDateStamp，原本有校驗和時重新計算。fGoingDown 時新基底＝輸入位址減去以 64 KiB 對齊的映像大小，否則為輸入位址對齊 64 KiB；
//   fReBase 為 FALSE 時只回報大小與基底；IMAGE_FILE_SYSTEM 映像在 fRebaseSysfileOk 為 FALSE 時維持原基底。已分離符號且指定 SymbolPath 時
//   一併以 UpdateDebugInfoFile 的規則更新 .dbg。其他重定位類型（ARM／MIPS 指令重定位）回 ERROR_NOT_SUPPORTED。
// - UpdateDebugInfoFile／UpdateDebugInfoFileEx：在 SymbolPath 各目錄（未指定時為映像所在目錄）找「<副檔名>\<名稱>.dbg」或「<名稱>.dbg」，
//   找不到再遞迴搜尋；以呼叫端的 IMAGE_NT_HEADERS 更新 IMAGE_SEPARATE_DEBUG_HEADER 與區段表（區段數改變時順移其後資料並修正除錯目錄位移）。
//   Ex 版的 OldChecksum 與 .dbg 記錄不同時加上 IMAGE_SEPARATE_DEBUG_MISMATCH，仍回 TRUE 但設定 ERROR_INVALID_DATA。
// - SplitSymbols：把除錯目錄內容複製到 .dbg（標頭＋區段表＋匯出名稱＋除錯目錄＋資料），映像內未對映（AddressOfRawData＝0）的除錯資料移出，
//   除錯目錄改為已對映項目加一筆 IMAGE_DEBUG_TYPE_MISC（EXENAME），設定 IMAGE_FILE_DEBUG_STRIPPED 並重算校驗和。.dbg 放在
//   SymbolsPath（未指定時為映像目錄）下的「<副檔名>」子目錄；SPLITSYM_SYMBOLPATH_IS_SRC 時直接放在 SymbolsPath。
//   限制：不解析 CodeView 內容，SPLITSYM_REMOVE_PRIVATE 不刪減私有符號；FileHeader.PointerToSymbolTable 的 COFF 符號表保留在映像；
//   含 Authenticode 憑證表的映像回 ERROR_NOT_SUPPORTED（改寫會使簽章失效）。
// - ImageGetDigestStream：以檔案對映把要摘要的範圍依序交給 DIGEST_FUNCTION：標頭（略過 CheckSum 與憑證目錄項）、依檔案位置排序的區段
//   原始資料、最後區段之後到檔尾的資料（不含憑證表）。未指定 CERT_PE_IMAGE_DIGEST_RESOURCES 時略過資源目錄範圍；未指定
//   CERT_PE_IMAGE_DIGEST_DEBUG_INFO 時略過除錯資料與區段之後的資料；未指定 CERT_PE_IMAGE_DIGEST_ALL_IMPORT_INFO 時略過 IAT 與繫結匯入表
//   （繫結會改寫）。三個旗標都指定時範圍與 Authenticode 的 PE 雜湊相同；部分旗標時的略過範圍是引擎的定義。
if(name=="ReBaseImage" || name=="ReBaseImage64" || name=="SplitSymbols" || name=="UpdateDebugInfoFile" || name=="UpdateDebugInfoFileEx" || name=="ImageGetDigestStream"){
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto invalid_handle=x86_?UINT64_C(0xffffffff):UINT64_MAX;
    const auto r16=[](std::span<const std::uint8_t> b,std::size_t at)->std::uint32_t{return at+2<=b.size()?b[at]|(std::uint32_t{b[at+1]}<<8):0U;};
    const auto r32=[](std::span<const std::uint8_t> b,std::size_t at)->std::uint32_t{
        return at+4<=b.size()?b[at]|(std::uint32_t{b[at+1]}<<8)|(std::uint32_t{b[at+2]}<<16)|(std::uint32_t{b[at+3]}<<24):0U;};
    const auto r64=[&](std::span<const std::uint8_t> b,std::size_t at)->std::uint64_t{return r32(b,at)|(std::uint64_t{r32(b,at+4)}<<32);};
    const auto w=[](std::vector<std::uint8_t>& b,std::size_t at,std::uint64_t value,unsigned width){for(unsigned i=0;i<width && at+i<b.size();++i)b[at+i]=static_cast<std::uint8_t>(value>>(8*i));};
    // PE 版面：NT 標頭、選用標頭、資料目錄與區段表的檔案位移。
    struct Pe {std::size_t nt{},optional{},directories{},sections{};std::uint32_t directory_count{},section_count{},headers{};bool plus{};};
    const auto parse=[&](std::span<const std::uint8_t> b)->std::optional<Pe>{
        if(b.size()<0x40 || b[0]!='M' || b[1]!='Z')return std::nullopt;
        Pe pe;pe.nt=r32(b,0x3c);if(pe.nt+24>b.size() || r32(b,pe.nt)!=0x4550U)return std::nullopt;
        pe.optional=pe.nt+24;const auto magic=r16(b,pe.optional);if(magic!=0x10b && magic!=0x20b)return std::nullopt;
        pe.plus=magic==0x20b;const auto optional_size=r16(b,pe.nt+20);
        pe.directory_count=std::min<std::uint32_t>(r32(b,pe.optional+(pe.plus?108U:92U)),16);pe.directories=pe.optional+(pe.plus?112U:96U);
        pe.section_count=r16(b,pe.nt+6);pe.sections=pe.optional+optional_size;pe.headers=r32(b,pe.optional+60);
        if(pe.directories+pe.directory_count*8ULL>b.size() || pe.sections+pe.section_count*40ULL>b.size() || pe.section_count>96)return std::nullopt;
        return pe;
    };
    const auto directory=[&](std::span<const std::uint8_t> b,const Pe& pe,unsigned index)->std::pair<std::uint32_t,std::uint32_t>{
        if(index>=pe.directory_count)return {0,0};return {r32(b,pe.directories+index*8U),r32(b,pe.directories+index*8U+4)};};
    // RVA → 檔案位移（只接受落在區段原始資料內的位址；標頭內的 RVA 即檔案位移）。
    const auto offset_of=[&](std::span<const std::uint8_t> b,const Pe& pe,std::uint32_t rva,std::uint32_t size=1)->std::optional<std::size_t>{
        if(rva<pe.headers)return rva+std::size_t{size}<=b.size()?std::optional<std::size_t>{rva}:std::nullopt;
        for(std::uint32_t i=0;i<pe.section_count;++i){
            const auto at=pe.sections+i*40ULL;const auto start=r32(b,at+12),raw_size=r32(b,at+16),raw=r32(b,at+20);
            if(rva>=start && std::uint64_t{rva}-start+size<=raw_size){const auto position=std::size_t{raw}+(rva-start);if(position+size<=b.size())return position;return std::nullopt;}
        }
        return std::nullopt;
    };
    // PE 校驗和：CheckSum 欄位視為 0，16 位元字組累加折回後加上檔案長度。
    const auto checksum=[&](std::span<const std::uint8_t> b,const Pe& pe){
        const auto field=pe.optional+64;std::uint32_t partial=0;
        for(std::size_t i=0;i<b.size();i+=2){
            std::uint32_t word=b[i]|(i+1<b.size()?std::uint32_t{b[i+1]}<<8:0U);if(i>=field && i<field+4)word=0;
            partial+=word;partial=(partial>>16)+(partial&0xffffU);
        }
        return static_cast<std::uint32_t>(static_cast<std::uint16_t>((partial>>16)+partial))+static_cast<std::uint32_t>(b.size());
    };
    GuestScratch scratch(*this,memory,state);constexpr std::uint32_t chunk=65536;
    const auto buffer=scratch.allocate(chunk),cell=scratch.allocate(8);
    if(!buffer || !cell){fail(8);arg.return_to(state,0);return std::nullopt;}
    const auto open=[&](const std::u16string& path,bool write)->std::uint64_t{
        const auto text_path=scratch.text(path);if(!text_path){last_error_=8;return invalid_handle;}
        return nested_service(state,memory,"kernel32.dll","CreateFileW",{text_path,write?0xc0000000U:0x80000000U,write?1U:3U,0,3,0x80,0});};
    const auto close=[&](std::uint64_t file){const auto saved=last_error_;(void)nested_service(state,memory,"kernel32.dll","CloseHandle",{file});last_error_=saved;};
    const auto read_all=[&](std::uint64_t file,std::vector<std::uint8_t>& out)->bool{
        out.clear();memory.store(GuestAddress{cell},32,0);
        const auto low=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","GetFileSize",{file,cell}));
        if(low==0xffffffffU && last_error_)return false;
        if(memory.load(GuestAddress{cell},32) || low>(1U<<30)){last_error_=8;return false;}
        if(static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","SetFilePointer",{file,0,0,0}))==0xffffffffU)return false;
        out.resize(low);
        for(std::size_t done=0;done<out.size();){
            const auto part=static_cast<std::uint32_t>(std::min<std::size_t>(chunk,out.size()-done));memory.store(GuestAddress{cell},32,0);
            if(!(nested_service(state,memory,"kernel32.dll","ReadFile",{file,buffer,part,cell,0})&UINT32_MAX))return false;
            const auto got=static_cast<std::uint32_t>(memory.load(GuestAddress{cell},32));if(!got || got>part){last_error_=13;return false;}
            memory.read(GuestAddress{buffer},std::span(out).subspan(done,got));done+=got;
        }
        return true;
    };
    const auto write_all=[&](std::uint64_t file,std::span<const std::uint8_t> data)->bool{
        if(static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","SetFilePointer",{file,0,0,0}))==0xffffffffU)return false;
        for(std::size_t done=0;done<data.size();){
            const auto part=static_cast<std::uint32_t>(std::min<std::size_t>(chunk,data.size()-done));memory.write(GuestAddress{buffer},data.subspan(done,part));
            memory.store(GuestAddress{cell},32,0);
            if(!(nested_service(state,memory,"kernel32.dll","WriteFile",{file,buffer,part,cell,0})&UINT32_MAX))return false;
            if(memory.load(GuestAddress{cell},32)!=part){last_error_=29;return false;} // ERROR_WRITE_FAULT
            done+=part;
        }
        return (nested_service(state,memory,"kernel32.dll","SetEndOfFile",{file})&UINT32_MAX)!=0;
    };
    const auto split_name=[](const std::u16string& path){
        const auto slash=path.find_last_of(u"\\/");const auto file=slash==path.npos?path:path.substr(slash+1);
        const auto dot=file.rfind(u'.');
        return std::tuple{slash==path.npos?std::u16string{}:path.substr(0,slash),dot==file.npos?file:file.substr(0,dot),dot==file.npos?std::u16string{}:file.substr(dot+1)};
    };
    const auto store_path=[&](std::uint64_t out,const std::u16string& path){
        if(!out)return;auto bytes=utf16_to_ansi(path);if(bytes.size()>259)bytes.resize(259);
        std::vector<std::uint8_t> data(bytes.begin(),bytes.end());data.push_back(0);memory.write(GuestAddress{out},data);};
    // .dbg 的更新：nt 為 IMAGE_NT_HEADERS 開頭（簽章起算）的位元組，sections 為區段表。
    const auto update_dbg=[&](const std::u16string& image,const std::u16string& search,std::span<const std::uint8_t> nt,std::span<const std::uint8_t> sections,
                              std::optional<std::uint32_t> old_checksum,std::uint64_t path_out)->bool{
        auto [directory_name,base,extension]=split_name(normalized_windows_path(image,runtime_.current_directory));
        const auto file=base+u".dbg";std::u16string found;
        std::vector<std::u16string> roots;
        for(std::size_t at=0;at<search.size();){
            const auto end=search.find(u';',at);auto element=search.substr(at,end==search.npos?search.npos:end-at);
            if(!element.empty())roots.push_back(normalized_windows_path(element,runtime_.current_directory));
            if(end==search.npos)break;at=end+1;
        }
        if(roots.empty())roots.push_back(directory_name);
        const auto exists=[&](const std::u16string& path){const auto info=filesystem_.information(utf16_to_utf8(path));return !info.error && !(info.metadata.attributes&0x10);};
        for(const auto& root:roots){
            for(const auto& candidate:{root+u"\\"+extension+u"\\"+file,root+u"\\"+file})if(found.empty() && exists(candidate))found=candidate;
            if(found.empty()){auto tree=find_tree_files(root,file,1);if(!tree.empty())found=tree.front();}
            if(!found.empty())break;
        }
        if(found.empty()){last_error_=2;return false;}
        const auto handle=open(found,true);if(handle==invalid_handle)return false;
        std::vector<std::uint8_t> dbg;
        if(!read_all(handle,dbg)){close(handle);return false;}
        if(dbg.size()<48 || r16(dbg,0)!=0x4944U){close(handle);last_error_=11;return false;} // ERROR_BAD_FORMAT
        const auto old_sections=r32(dbg,24),names=r32(dbg,28),directory_size=r32(dbg,32);
        const auto rest=48+std::uint64_t{old_sections}*40;
        if(rest>dbg.size() || rest+names+directory_size>dbg.size()){close(handle);last_error_=11;return false;}
        const auto count=static_cast<std::uint32_t>(sections.size()/40);const auto delta=static_cast<std::int64_t>(count)-static_cast<std::int64_t>(old_sections);
        std::vector<std::uint8_t> out(dbg.begin(),dbg.begin()+48);out.insert(out.end(),sections.begin(),sections.end());
        out.insert(out.end(),dbg.begin()+static_cast<std::ptrdiff_t>(rest),dbg.end());
        const auto directories=48+std::size_t{count}*40+names;
        for(std::uint32_t i=0;i<directory_size/28;++i){const auto at=directories+i*28U+24;if(const auto raw=r32(out,at))w(out,at,static_cast<std::uint64_t>(static_cast<std::int64_t>(raw)+delta*40),4);}
        const auto optional=std::size_t{24};const bool plus=r16(nt,optional)==0x20b;
        std::uint32_t flags=r16(dbg,2);const auto previous=r32(dbg,12);
        if(old_checksum && *old_checksum!=previous)flags|=0x8000U; // IMAGE_SEPARATE_DEBUG_MISMATCH
        w(out,2,flags,2);w(out,4,r16(nt,4),2);w(out,6,r16(nt,22),2);w(out,8,r32(nt,8),4);w(out,12,r32(nt,optional+64),4);
        w(out,16,plus?r64(nt,optional+24):r32(nt,optional+28),4);w(out,20,r32(nt,optional+56),4);w(out,24,count,4);w(out,36,r32(nt,optional+32),4);
        const bool written=write_all(handle,out);close(handle);if(!written)return false;
        store_path(path_out,found);
        if(old_checksum && *old_checksum!=previous)last_error_=13;
        return true;
    };
    try{
        if(name=="UpdateDebugInfoFile" || name=="UpdateDebugInfoFileEx"){
            // (ImageFileName, SymbolPath, DebugFilePath, PIMAGE_NT_HEADERS32 NtHeaders[, OldChecksum])
            if(!arg(0) || !arg(2) || !arg(3)){fail(87);arg.return_to(state,0);return std::nullopt;}
            if(memory.load(GuestAddress{arg(3)},32)!=0x4550U){fail(193);arg.return_to(state,0);return std::nullopt;}
            const auto optional_size=memory.load(GuestAddress{arg(3)+20},16),count=memory.load(GuestAddress{arg(3)+6},16);
            if(count>96){fail(193);arg.return_to(state,0);return std::nullopt;}
            std::vector<std::uint8_t> nt(24+optional_size),sections(count*40);memory.read(GuestAddress{arg(3)},nt);
            if(!sections.empty())memory.read(GuestAddress{arg(3)+24+optional_size},sections);
            const auto search=arg(1)?ansi_to_utf16(read_ansi(memory,arg(1),32768)):std::u16string{};
            const std::optional<std::uint32_t> old=name=="UpdateDebugInfoFileEx"?std::optional<std::uint32_t>{static_cast<std::uint32_t>(arg(4))}:std::nullopt;
            const auto saved=last_error_;last_error_=0;
            const bool ok=update_dbg(ansi_to_utf16(read_ansi(memory,arg(0),32768)),search,nt,sections,old,arg(2));
            if(ok && !last_error_)last_error_=saved;
            arg.return_to(state,ok?1:0);return std::nullopt;
        }
        if(name=="ReBaseImage" || name=="ReBaseImage64"){
            // (CurrentImageName, SymbolPath, fReBase, fRebaseSysfileOk, fGoingDown, CheckImageSize, OldImageSize*, OldImageBase*, NewImageSize*, NewImageBase*, TimeStamp)
            const bool wide_base=name=="ReBaseImage64";const auto base_bits=wide_base?std::uint8_t{64}:bits;
            const bool rebase=static_cast<std::uint32_t>(arg(2))!=0,system_ok=static_cast<std::uint32_t>(arg(3))!=0,down=static_cast<std::uint32_t>(arg(4))!=0;
            const auto limit=static_cast<std::uint32_t>(arg(5)),stamp=static_cast<std::uint32_t>(arg(10));
            if(!arg(0) || !arg(6) || !arg(7) || !arg(8) || !arg(9)){fail(87);arg.return_to(state,0);return std::nullopt;}
            const auto path=normalized_windows_path(ansi_to_utf16(read_ansi(memory,arg(0),32768)),runtime_.current_directory);
            const auto handle=open(path,rebase);if(handle==invalid_handle){arg.return_to(state,0);return std::nullopt;}
            std::vector<std::uint8_t> image;
            const auto failed=[&](std::uint32_t error){if(error)last_error_=error;close(handle);arg.return_to(state,0);return std::optional<std::uint32_t>{};};
            if(!read_all(handle,image))return failed(0);
            const auto pe=parse(image);if(!pe)return failed(193);
            const auto old_base=pe->plus?r64(image,pe->optional+24):r32(image,pe->optional+28);const auto size=r32(image,pe->optional+56);
            memory.store(GuestAddress{arg(6)},32,size);
            if(!wide_base && old_base>(x86_?UINT64_C(0xffffffff):UINT64_MAX))return failed(487);
            memory.store(GuestAddress{arg(7)},base_bits,old_base);
            if(limit && size>limit)return failed(24); // ERROR_BAD_LENGTH
            const auto requested=memory.load(GuestAddress{arg(9)},base_bits);const auto aligned=(std::uint64_t{size}+0xffffU)&~UINT64_C(0xffff);
            std::uint64_t target;
            if(down){if(requested<aligned)return failed(487);target=(requested-aligned)&~UINT64_C(0xffff);}
            else{if(requested>UINT64_MAX-0xffffU)return failed(487);target=(requested+0xffffU)&~UINT64_C(0xffff);}
            const auto characteristics=r16(image,pe->nt+22);
            if((characteristics&0x1000U) && !system_ok)target=old_base; // IMAGE_FILE_SYSTEM
            if((!pe->plus && target>0xffffffffULL) || (!wide_base && x86_ && target>0xffffffffULL) || !target)return failed(487); // ERROR_INVALID_ADDRESS
            memory.store(GuestAddress{arg(8)},32,size);memory.store(GuestAddress{arg(9)},base_bits,target);
            if(!rebase){close(handle);arg.return_to(state,1);return std::nullopt;}
            const auto delta=target-old_base;
            if(delta){
                const auto [reloc_rva,reloc_size]=directory(image,*pe,5);
                if((characteristics&1U) || !reloc_rva || !reloc_size)return failed(193); // IMAGE_FILE_RELOCS_STRIPPED
                const auto table=offset_of(image,*pe,reloc_rva,reloc_size);if(!table)return failed(193);
                for(std::size_t at=*table,end=*table+reloc_size;at+8<=end;){
                    const auto page=r32(image,at),block=r32(image,at+4);if(block<8 || at+block>end)return failed(193);
                    for(std::size_t entry=at+8;entry+2<=at+block;entry+=2){
                        const auto value=r16(image,entry);const auto type=value>>12;if(!type)continue;
                        const auto location=offset_of(image,*pe,page+(value&0xfffU),type==10?8U:type==3?4U:2U);
                        if(!location)return failed(193);
                        if(type==3)w(image,*location,r32(image,*location)+static_cast<std::uint32_t>(delta),4);
                        else if(type==10)w(image,*location,r64(image,*location)+delta,8);
                        else if(type==2)w(image,*location,r16(image,*location)+(delta&0xffffU),2);
                        else if(type==1)w(image,*location,((std::uint64_t{r16(image,*location)}<<16)+delta)>>16,2);
                        else if(type==4){
                            // 下一筆是低 16 位元（帶號），四捨五入到高半部。
                            entry+=2;if(entry+2>at+block)return failed(193);
                            const auto low=static_cast<std::int16_t>(r16(image,entry));
                            const auto full=(std::uint64_t{r16(image,*location)}<<16)+static_cast<std::uint64_t>(static_cast<std::int64_t>(low))+delta+0x8000U;
                            w(image,*location,full>>16,2);
                        }else return failed(50); // 指令編碼式重定位（ARM／MIPS／Thumb）不支援
                    }
                    at+=block;
                }
            }
            if(pe->plus)w(image,pe->optional+24,target,8);else w(image,pe->optional+28,target,4);
            w(image,pe->nt+8,stamp?stamp:r32(image,pe->nt+8)+1U,4); // TimeStamp 為 0：原時間戳記加 1 秒
            if(r32(image,pe->optional+64))w(image,pe->optional+64,checksum(image,*pe),4);
            if(!write_all(handle,image))return failed(0);
            close(handle);
            if((characteristics&0x200U) && arg(1)){
                // 已分離符號：以改寫後的標頭更新 .dbg（找不到 .dbg 不影響重定位結果）。
                const auto saved=last_error_;
                const std::span<const std::uint8_t> nt(image.data()+pe->nt,pe->sections-pe->nt),sections(image.data()+pe->sections,pe->section_count*40ULL);
                (void)update_dbg(path,ansi_to_utf16(read_ansi(memory,arg(1),32768)),nt,sections,std::nullopt,0);
                last_error_=saved;
            }
            arg.return_to(state,1);return std::nullopt;
        }
        if(name=="SplitSymbols"){
            // (ImageName, SymbolsPath, SymbolFilePath, Flags)：SPLITSYM_REMOVE_PRIVATE 1、EXTRACT_ALL 2、SYMBOLPATH_IS_SRC 4。
            const auto flags=static_cast<std::uint32_t>(arg(3));
            if(!arg(0) || !arg(2) || (flags&~7U)){fail(87);arg.return_to(state,0);return std::nullopt;}
            const auto path=normalized_windows_path(ansi_to_utf16(read_ansi(memory,arg(0),32768)),runtime_.current_directory);
            const auto handle=open(path,true);if(handle==invalid_handle){arg.return_to(state,0);return std::nullopt;}
            std::vector<std::uint8_t> image;
            const auto failed=[&](std::uint32_t error){if(error)last_error_=error;close(handle);arg.return_to(state,0);return std::optional<std::uint32_t>{};};
            if(!read_all(handle,image))return failed(0);
            const auto pe=parse(image);if(!pe)return failed(193);
            const auto characteristics=r16(image,pe->nt+22);
            if(characteristics&0x200U)return failed(85); // 已分離：ERROR_ALREADY_ASSIGNED
            if(directory(image,*pe,4).first)return failed(50);
            const auto [debug_rva,debug_size]=directory(image,*pe,6);const auto entries=debug_size/28;
            const auto debug_at=entries?offset_of(image,*pe,debug_rva,entries*28):std::nullopt;
            if(!entries || !debug_at)return failed(193);
            // .dbg：標頭、區段表、匯出名稱（各以 NUL 結尾，最後多一個 NUL）、除錯目錄、資料。
            std::vector<std::uint8_t> names;
            if(const auto [export_rva,export_size]=directory(image,*pe,0);export_rva && export_size>=40){
                if(const auto exports=offset_of(image,*pe,export_rva,40)){
                    const auto count=r32(image,*exports+24);const auto table=offset_of(image,*pe,r32(image,*exports+32),count*4);
                    for(std::uint32_t i=0;table && i<count && i<65536;++i)if(const auto label=offset_of(image,*pe,r32(image,*table+i*4ULL))){
                        for(auto at=*label;at<image.size() && image[at];++at)names.push_back(image[at]);names.push_back(0);
                    }
                    if(!names.empty())names.push_back(0);
                    while(names.size()%4)names.push_back(0);
                }
            }
            std::vector<std::uint8_t> dbg(48);const auto section_bytes=std::span<const std::uint8_t>(image).subspan(pe->sections,pe->section_count*40ULL);
            dbg.insert(dbg.end(),section_bytes.begin(),section_bytes.end());dbg.insert(dbg.end(),names.begin(),names.end());
            const auto directories_at=dbg.size();dbg.insert(dbg.end(),image.begin()+static_cast<std::ptrdiff_t>(*debug_at),image.begin()+static_cast<std::ptrdiff_t>(*debug_at+entries*28));
            std::vector<std::size_t> moved;std::size_t first_moved=image.size();
            for(std::uint32_t i=0;i<entries;++i){
                const auto at=*debug_at+i*28ULL;const auto data_size=r32(image,at+16),mapped=r32(image,at+20),raw=r32(image,at+24);
                if(!data_size || !raw || std::uint64_t{raw}+data_size>image.size()){w(dbg,directories_at+i*28ULL+24,0,4);continue;}
                while(dbg.size()%4)dbg.push_back(0);
                w(dbg,directories_at+i*28ULL+24,dbg.size(),4);dbg.insert(dbg.end(),image.begin()+raw,image.begin()+raw+data_size);
                if(!mapped){moved.push_back(i);first_moved=std::min<std::size_t>(first_moved,raw);}
            }
            const auto optional=pe->optional;
            w(dbg,0,0x4944U,2);w(dbg,4,r16(image,pe->nt+4),2);w(dbg,6,characteristics|0x200U,2);w(dbg,8,r32(image,pe->nt+8),4);
            w(dbg,12,r32(image,optional+64),4);w(dbg,16,pe->plus?r64(image,optional+24):r32(image,optional+28),4);w(dbg,20,r32(image,optional+56),4);
            w(dbg,24,pe->section_count,4);w(dbg,28,names.size(),4);w(dbg,32,entries*28ULL,4);w(dbg,36,r32(image,optional+32),4);
            // 映像：保留已對映項目，未對映項目改成一筆 MISC（EXENAME）；未對映資料若全在最後一個區段之後就截掉。
            auto [directory_name,base,extension]=split_name(path);
            std::size_t sections_end=pe->headers;
            for(std::uint32_t i=0;i<pe->section_count;++i){const auto at=pe->sections+i*40ULL;if(r32(image,at+16))sections_end=std::max<std::size_t>(sections_end,std::size_t{r32(image,at+20)}+r32(image,at+16));}
            const auto symbols=r32(image,pe->nt+8+4);
            if(!moved.empty() && first_moved>=sections_end && (!symbols || symbols<first_moved))image.resize(first_moved);
            std::vector<std::uint8_t> kept;
            for(std::uint32_t i=0;i<entries;++i)if(std::find(moved.begin(),moved.end(),i)==moved.end()){const auto at=static_cast<std::ptrdiff_t>(*debug_at+i*28ULL);kept.insert(kept.end(),image.begin()+at,image.begin()+at+28);}
            if(!moved.empty()){
                while(image.size()%4)image.push_back(0);
                const auto misc_name=utf16_to_ansi(base+u"."+extension);std::vector<std::uint8_t> misc(12);misc.insert(misc.end(),misc_name.begin(),misc_name.end());
                misc.push_back(0);while(misc.size()%4)misc.push_back(0);w(misc,0,1,4);w(misc,4,misc.size(),4);
                std::vector<std::uint8_t> entry(28);w(entry,8,r32(image,*debug_at+moved.front()*28ULL+8),4);w(entry,12,4,4);w(entry,16,misc.size(),4);w(entry,24,image.size(),4);
                image.insert(image.end(),misc.begin(),misc.end());kept.insert(kept.end(),entry.begin(),entry.end());
            }
            std::copy(kept.begin(),kept.end(),image.begin()+static_cast<std::ptrdiff_t>(*debug_at));
            std::fill(image.begin()+static_cast<std::ptrdiff_t>(*debug_at+kept.size()),image.begin()+static_cast<std::ptrdiff_t>(*debug_at+entries*28ULL),0);
            w(image,pe->directories+6*8+4,kept.size(),4);w(image,pe->nt+22,characteristics|0x200U,2);
            if(r32(image,optional+64))w(image,optional+64,checksum(image,*pe),4);
            // .dbg 位置：SymbolsPath（或映像目錄）\<副檔名>\<名稱>.dbg；SYMBOLPATH_IS_SRC 時不加子目錄。
            auto folder=arg(1)?normalized_windows_path(ansi_to_utf16(read_ansi(memory,arg(1),32768)),runtime_.current_directory):directory_name;
            if(!(flags&4U) && !extension.empty()){
                folder+=u"\\"+extension;const auto folder_text=scratch.text(folder);
                if(!folder_text)return failed(8);
                if(!(nested_service(state,memory,"kernel32.dll","CreateDirectoryW",{folder_text,0})&UINT32_MAX) && last_error_!=183)return failed(0);
            }
            const auto target=folder+u"\\"+base+u".dbg";const auto target_text=scratch.text(target);if(!target_text)return failed(8);
            const auto output=nested_service(state,memory,"kernel32.dll","CreateFileW",{target_text,0x40000000U,0,0,2,0x80,0}); // CREATE_ALWAYS
            if(output==invalid_handle)return failed(0);
            if(!write_all(output,dbg)){close(output);return failed(0);}
            close(output);
            if(!write_all(handle,image))return failed(0);
            close(handle);store_path(arg(2),target);arg.return_to(state,1);return std::nullopt;
        }
        // ImageGetDigestStream(FileHandle, DigestLevel, DigestFunction, DigestHandle)
        const auto level=static_cast<std::uint32_t>(arg(1));
        if(!arg(0) || arg(0)==invalid_handle || !arg(2) || (level&~7U)){fail(87);arg.return_to(state,0);return std::nullopt;}
        const auto mapping=nested_service(state,memory,"kernel32.dll","CreateFileMappingA",{arg(0),0,2,0,0,0});
        if(!mapping){arg.return_to(state,0);return std::nullopt;}
        const auto view=nested_service(state,memory,"kernel32.dll","MapViewOfFile",{mapping,4,0,0,0});close(mapping);
        if(!view){arg.return_to(state,0);return std::nullopt;}
        memory.store(GuestAddress{cell},32,0);
        const auto file_size=static_cast<std::uint32_t>(nested_service(state,memory,"kernel32.dll","GetFileSize",{arg(0),cell}));
        const auto unmap=[&]{const auto saved=last_error_;(void)nested_service(state,memory,"kernel32.dll","UnmapViewOfFile",{view});last_error_=saved;};
        if(memory.load(GuestAddress{cell},32) || file_size>(1U<<30)){unmap();fail(8);arg.return_to(state,0);return std::nullopt;}
        std::vector<std::uint8_t> image(file_size);if(file_size)memory.read(GuestAddress{view},image);
        const auto pe=parse(image);if(!pe || pe->headers>image.size()){unmap();fail(193);arg.return_to(state,0);return std::nullopt;}
        // 先算出要摘要的範圍，再扣除各種略過範圍。
        std::vector<std::pair<std::size_t,std::size_t>> include,exclude;
        include.emplace_back(0,pe->headers);
        exclude.emplace_back(pe->optional+64,pe->optional+68);
        if(pe->directory_count>4)exclude.emplace_back(pe->directories+32,pe->directories+40);
        std::vector<std::pair<std::size_t,std::size_t>> sections;std::size_t sections_end=pe->headers;
        for(std::uint32_t i=0;i<pe->section_count;++i){
            const auto at=pe->sections+i*40ULL;const auto raw=r32(image,at+20),raw_size=r32(image,at+16);
            if(!raw_size || raw>=image.size())continue;const auto end=std::min<std::size_t>(image.size(),std::size_t{raw}+raw_size);
            sections.emplace_back(raw,end);sections_end=std::max(sections_end,end);
        }
        std::sort(sections.begin(),sections.end());include.insert(include.end(),sections.begin(),sections.end());
        const auto [certificate_at,certificate_size]=directory(image,*pe,4); // 憑證目錄是檔案位移
        if(level&1U){if(sections_end<image.size())include.emplace_back(sections_end,image.size());}
        if(certificate_at && certificate_size)exclude.emplace_back(certificate_at,std::size_t{certificate_at}+certificate_size);
        const auto exclude_rva=[&](unsigned index){
            const auto [rva,size]=directory(image,*pe,index);if(!rva || !size)return;
            if(const auto at=offset_of(image,*pe,rva,size))exclude.emplace_back(*at,*at+size);};
        if(!(level&2U))exclude_rva(2);
        if(!(level&4U)){exclude_rva(12);exclude_rva(11);}
        if(!(level&1U)){
            const auto [debug_rva,debug_size]=directory(image,*pe,6);
            if(const auto at=debug_rva?offset_of(image,*pe,debug_rva,debug_size):std::nullopt)
                for(std::uint32_t i=0;i<debug_size/28;++i){const auto raw=r32(image,*at+i*28ULL+24),size=r32(image,*at+i*28ULL+16);if(raw && size)exclude.emplace_back(raw,std::size_t{raw}+size);}
        }
        std::vector<std::pair<std::size_t,std::size_t>> ranges;
        for(auto [start,end]:include){
            std::vector<std::pair<std::size_t,std::size_t>> pieces{{start,end}};
            for(const auto& [cut_start,cut_end]:exclude){
                std::vector<std::pair<std::size_t,std::size_t>> next;
                for(const auto& [a,b]:pieces){
                    if(cut_end<=a || cut_start>=b){next.emplace_back(a,b);continue;}
                    if(cut_start>a)next.emplace_back(a,cut_start);
                    if(cut_end<b)next.emplace_back(cut_end,b);
                }
                pieces=std::move(next);
            }
            for(const auto& piece:pieces)if(piece.second>piece.first)ranges.push_back(piece);
        }
        return nested_continuation(state,memory,service.symbol,[this,service,view,ranges](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);bool ok=true;
            for(const auto& [start,end]:ranges){
                if(!(static_cast<std::uint32_t>(co_await service_callback::call(call(2),{call(3),view+start,end-start})))){ok=false;break;}
            }
            const auto saved=last_error_;(void)nested_service(s,m,"kernel32.dll","UnmapViewOfFile",{view});last_error_=saved;
            call.return_to(s,ok?1U:0U);co_return std::optional<std::uint32_t>{};
        });
    }catch(const MemoryFault&){fail(998);arg.return_to(state,0);return std::nullopt;}
}
