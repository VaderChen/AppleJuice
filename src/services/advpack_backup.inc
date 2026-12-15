// advpack.dll 的 IE4 備份／還原與每位使用者安裝存根（advpub.h）。包含於 invoke_shell_utilities 的協程內；
// call／api／text／scratch／finish／unit／bits／name 由外層提供；沒有後綴的名稱是 ANSI 版。
// - FileSaveRestore／FileSaveRestoreOnINF：備份放在〈備份目錄〉\〈基底名稱〉.ini 的 [backup] 區段與同名 .dat（備份目錄省略時為 Windows 目錄）。
//   每個檔案一行「屬性,大小,最後寫入時間低位,高位,.dat 位移,CRC32,參考計數」；屬性 -1 表示原本不存在（與 AddDelBackupEntry／FileSaveMarkNotExist
//   寫入的 "-1,0,0,0,0,0,-1" 相同），參考計數 -1 表示不計數。.dat 依序存放原始內容。已有備份的檔案不再覆寫（保留最早的原始狀態）。
//   AFSR_BACKNEW：原本不存在的檔案也記下（還原時刪除，AFSR_NODELETENEW 時保留）。AFSR_UPDREFCNT／AFSR_EXTRAINCREFCNT：備份時參考計數加一／加二；
//   AFSR_USEREFCNT：還原時參考計數大於 1 只遞減不還原。IE4_FRDOALL：還原備份中的全部檔案。IE4_NO_CRC_MAPPING：不計算／驗證 CRC。
//   還原先驗證 CRC，再寫回內容、時間與屬性並刪除該行；檔案使用中時寫到同目錄暫存檔，以 MoveFileEx 延到重新開機時取代。區段清空後刪除 .ini 與 .dat。
// - FileSaveRestoreOnINF／RebootCheckOnInstall：INF 安裝區段的 CopyFiles／DelFiles／RenFiles 指到的目的檔（目的目錄依 DestinationDirs，經 SetupGetTargetPath）。
//   RebootCheckOnInstall：任一已存在的目的檔無法以獨占寫入開啟（共用違規／鎖定違規）時需要重新開機（S_OK），否則 S_FALSE。
// - RegSaveRestore／RegSaveRestoreOnINF／RegRestoreAll：備份放在呼叫者給的備份機碼，每項一個 REG_BINARY 值（前 4 位元組是標頭），名稱為
//   「種類,根,子機碼長度,子機碼,值名稱」：V 值（標頭＝原型別，0xFFFFFFFF 表示原本沒有這個值；其後是原資料）、K 整個機碼（還原時刪除目前的樹，
//   再由 S／V 重建；0xFFFFFFFF 表示原本沒有這個機碼）、S K 底下的子機碼、P 機碼是否存在（原本沒有時還原會刪除）。已有的項目不覆寫。
//   沒有值名稱時備份整個機碼；IE4_NOENUMKEY 時只備份機碼本身的值（P＋V），不列舉子機碼。不還原時的 ARSR_REMOVREGBKDATA：只刪除備份項目。
//   RegSaveRestoreOnINF：ARSR_REGSECTION 表示區段本身就是登錄區段，否則讀取 AddReg／DelReg 指令；有值名稱欄的行備份該值，
//   DelReg 刪除整個機碼的行備份整個機碼，AddReg 只有機碼的行記錄機碼是否存在。HKCU 的項目放在 HKCU 備份機碼，其他根放在 HKLM 備份機碼；HKR 不處理。
// - UserInstStubWrapper／UserUnInstStubWrapper：執行 HKLM\Software\Microsoft\Active Setup\Installed Components\〈GUID〉的 RealStubPath 並等待結束；
//   元件機碼不存在時 E_FAIL，沒有 RealStubPath 時 S_OK。
// 限制：不顯示訊息與進度視窗（標題與視窗參數不使用）。
if(service.family=="advpack.dll" && (name.starts_with("FileSaveRestore") || name.starts_with("RebootCheckOnInstall") || name.starts_with("RegRestoreAll") ||
                                     name.starts_with("RegSaveRestore") || name.starts_with("UserInstStubWrapper") || name.starts_with("UserUnInstStubWrapper"))){
    const bool unicode=name.ends_with('W');const auto invalid_handle=x86_?0xffffffffULL:~0ULL;
    const std::uint64_t local_machine=x86_?0x80000002ULL:0xffffffff80000002ULL;
    const auto str_at=[&](std::uint64_t pointer){return !pointer?std::u16string{}:unicode?read_utf16(m,GuestAddress{pointer},32768):ansi_to_utf16_lossy(read_ansi(m,pointer,32768));};
    // GetLastError → HRESULT（SetupAPI 的 0xE000xxxx 錯誤用 FACILITY_SETUPAPI）。
    const auto last_hresult=[&]()->service_callback::Task<std::uint32_t>{
        const auto error=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetLastError",{}));
        co_return !error?e_fail:(error&0xe0000000U)==0xe0000000U?0x800f0000U|(error&0xffffU):(error&0x80000000U)?error:hresult_win32(error);};
    const auto number=[](long long value){const auto digits=std::to_string(value);std::u16string out;for(const char c:digits)out.push_back(static_cast<char16_t>(c));return out;};
    const auto unsigned_number=[](std::uint64_t value){const auto digits=std::to_string(value);std::u16string out;for(const char c:digits)out.push_back(static_cast<char16_t>(c));return out;};
    const auto parse_number=[](std::u16string_view digits)->std::optional<long long>{
        bool negative=false;if(!digits.empty() && digits.front()==u'-'){negative=true;digits.remove_prefix(1);}
        if(digits.empty() || digits.size()>19)return std::nullopt;std::uint64_t value=0;
        for(const auto c:digits){if(c<u'0' || c>u'9')return std::nullopt;value=value*10+static_cast<std::uint64_t>(c-u'0');}
        return negative?-static_cast<long long>(value):static_cast<long long>(value);};
    struct BackupFile {long long attributes{-1};std::uint64_t size{},time{},offset{};std::uint32_t crc{};long long count{-1};};
    const auto format_entry=[&](const BackupFile& entry){
        return number(entry.attributes)+u","+unsigned_number(entry.size)+u","+unsigned_number(entry.time&0xffffffffU)+u","+unsigned_number(entry.time>>32)+u","+
               unsigned_number(entry.offset)+u","+unsigned_number(entry.crc)+u","+number(entry.count);};
    const auto parse_entry=[&](std::u16string_view value)->std::optional<BackupFile>{
        std::array<long long,7> parts{};std::size_t index=0;
        while(index<7){
            const auto comma=value.find(u',');auto part=value.substr(0,comma);
            while(!part.empty() && part.front()==u' ')part.remove_prefix(1);
            while(!part.empty() && part.back()==u' ')part.remove_suffix(1);
            const auto parsed=parse_number(part);if(!parsed)return std::nullopt;parts[index++]=*parsed;
            if(comma==value.npos)break;value.remove_prefix(comma+1);
        }
        if(index<7)return std::nullopt;
        BackupFile entry;entry.attributes=parts[0];entry.size=static_cast<std::uint64_t>(parts[1]);
        entry.time=(static_cast<std::uint64_t>(parts[3])<<32)|(static_cast<std::uint64_t>(parts[2])&0xffffffffU);entry.offset=static_cast<std::uint64_t>(parts[4]);
        entry.crc=static_cast<std::uint32_t>(parts[5]);entry.count=parts[6];return entry;};
    // 以雙 NUL 結尾的檔案清單。
    const auto file_list=[&](std::uint64_t pointer){
        std::vector<std::u16string> files;
        for(std::uint64_t at=pointer;at && files.size()<4096;){
            if(unicode){auto item=read_utf16(m,GuestAddress{at},32768);if(item.empty())break;at+=(item.size()+1)*2;files.push_back(std::move(item));}
            else{const auto raw=read_ansi(m,at,32768);if(raw.empty())break;at+=raw.size()+1;files.push_back(ansi_to_utf16_lossy(raw));}
        }
        return files;};
    // (.ini, .dat) 的完整路徑；沒有基底名稱時 nullopt。
    const auto backup_paths=[&](std::u16string directory,std::u16string base)->service_callback::Task<std::optional<std::pair<std::u16string,std::u16string>>>{
        if(base.empty())co_return std::nullopt;
        if(directory.empty()){
            const auto buffer=scratch(520);const auto length=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetWindowsDirectoryW",{buffer,260}));
            if(!length || length>=260)co_return std::nullopt;directory=read_utf16(m,GuestAddress{buffer},260);
        }
        if(directory.back()!=u'\\' && directory.back()!=u'/')directory.push_back(u'\\');
        co_return std::pair<std::u16string,std::u16string>{directory+base+u".ini",directory+base+u".dat"};};
    constexpr std::uint32_t chunk_size=1U<<20;std::uint64_t chunk=0;
    // 由 from 讀 size 位元組（to 非 0 時寫入 to），回傳 (HRESULT, CRC32)。
    const auto copy_bytes=[&](std::uint64_t from,std::uint64_t to,std::uint64_t size,bool checksum)->service_callback::Task<std::pair<std::uint32_t,std::uint32_t>>{
        using Copied=std::pair<std::uint32_t,std::uint32_t>;
        if(!chunk)chunk=scratch(chunk_size);const auto count=scratch(4);std::vector<std::uint8_t> host;uLong crc=::crc32(0L,Z_NULL,0);
        for(std::uint64_t done=0;done<size;){
            const auto want=static_cast<std::uint32_t>(std::min<std::uint64_t>(size-done,chunk_size));
            if(!static_cast<std::uint32_t>(co_await api("kernel32.dll","ReadFile",{from,chunk,want,count,0}))){const auto status=co_await last_hresult();co_return Copied{status,0U};}
            const auto got=static_cast<std::uint32_t>(m.load(GuestAddress{count},32));
            if(got!=want)co_return Copied{hresult_win32(38),0U}; // ERROR_HANDLE_EOF：備份資料不完整
            if(checksum){host.resize(got);m.read(GuestAddress{chunk},host);crc=::crc32(crc,host.data(),static_cast<uInt>(got));}
            if(to && (!static_cast<std::uint32_t>(co_await api("kernel32.dll","WriteFile",{to,chunk,got,count,0})) || m.load(GuestAddress{count},32)!=got)){
                const auto status=co_await last_hresult();co_return Copied{status,0U};}
            done+=got;
        }
        co_return Copied{0U,static_cast<std::uint32_t>(crc)};};
    // SetFilePointer（低位＋高位指標，x86／x64 相同呼叫方式）；回傳新位置。
    const auto seek=[&](std::uint64_t handle,std::uint64_t offset,std::uint32_t method)->service_callback::Task<std::optional<std::uint64_t>>{
        const auto high=scratch(4);m.store(GuestAddress{high},32,offset>>32);
        const auto low=static_cast<std::uint32_t>(co_await api("kernel32.dll","SetFilePointer",{handle,offset&0xffffffffULL,high,method}));
        if(low==0xffffffffU && static_cast<std::uint32_t>(co_await api("kernel32.dll","GetLastError",{})))co_return std::nullopt;
        co_return (m.load(GuestAddress{high},32)<<32)|low;};
    const auto parent_folder=[](const std::u16string& path){const auto slash=path.find_last_of(u"\\/");return slash==path.npos?std::u16string{}:path.substr(0,slash);};
    const auto make_parents=[&](std::u16string path)->service_callback::Task<std::uint32_t>{
        for(std::size_t at=path.find_first_of(u"\\/",3);at!=path.npos;at=path.find_first_of(u"\\/",at+1))(void)co_await api("kernel32.dll","CreateDirectoryW",{text(path.substr(0,at)),0});
        co_return 0U;};
    // [backup] 區段的全部鍵（檔案路徑）。
    const auto section_keys=[&](std::uint64_t ini_at,std::uint64_t section_at)->service_callback::Task<std::vector<std::u16string>>{
        std::vector<std::u16string> keys;
        for(std::uint32_t capacity=32768;;capacity*=4){
            const auto buffer=scratch(std::size_t{capacity}*2);
            const auto length=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetPrivateProfileSectionW",{section_at,buffer,capacity,ini_at}));
            if(length+2>=capacity && capacity<(2U<<20))continue;
            const auto all=read_utf16_counted(m,GuestAddress{buffer},std::min(length,capacity));
            for(std::size_t at=0;at<all.size();){
                auto end=all.find(u'\0',at);if(end==all.npos)end=all.size();
                const auto line=std::u16string_view(all).substr(at,end-at);const auto equal=line.find(u'=');
                if(equal!=line.npos && equal>0)keys.emplace_back(line.substr(0,equal));
                at=end+1;
            }
            break;
        }
        co_return keys;};
    const auto section_empty=[&](std::uint64_t ini_at,std::uint64_t section_at)->service_callback::Task<bool>{
        const auto buffer=scratch(2*64);co_return !static_cast<std::uint32_t>(co_await api("kernel32.dll","GetPrivateProfileSectionW",{section_at,buffer,64,ini_at}));};
    // 備份清單中的檔案。
    const auto save_files=[&](std::vector<std::u16string> files,std::u16string ini,std::u16string dat_path,std::uint32_t flags)->service_callback::Task<std::uint32_t>{
        const auto section_at=text(u"backup"),ini_at=text(ini),value_at=scratch(2*512);
        const bool counting=(flags&0x200U)!=0;const long long increment=(flags&0x800U)?2:1;
        (void)co_await api("kernel32.dll","SetFileAttributesW",{ini_at,0x80});
        std::uint64_t dat=0;std::uint32_t status=0;
        for(const auto& file:files){
            if(file.empty())continue;const auto key=text(file);
            if(static_cast<std::uint32_t>(co_await api("kernel32.dll","GetPrivateProfileStringW",{section_at,key,text(u""),value_at,512,ini_at}))){
                // 已有備份：保留最早的原始狀態，只更新參考計數。
                if(counting){
                    if(auto existing=parse_entry(read_utf16(m,GuestAddress{value_at},512))){
                        existing->count=std::max(existing->count,0LL)+increment;
                        if(!static_cast<std::uint32_t>(co_await api("kernel32.dll","WritePrivateProfileStringW",{section_at,key,text(format_entry(*existing)),ini_at}))){status=co_await last_hresult();break;}
                    }
                }
                continue;
            }
            BackupFile entry;entry.count=counting?increment:-1;
            const auto attributes=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetFileAttributesW",{key}));
            if(attributes==0xffffffffU){
                // 原本不存在：AFSR_BACKNEW 時記下，還原時刪除。
                if((flags&0x2U) && !static_cast<std::uint32_t>(co_await api("kernel32.dll","WritePrivateProfileStringW",{section_at,key,text(format_entry(entry)),ini_at}))){
                    status=co_await last_hresult();break;}
                continue;
            }
            if(attributes&0x10U)continue; // 目錄不備份
            const auto source=co_await api("kernel32.dll","CreateFileW",{key,0x80000000ULL,3,0,3,0,0});
            if(!source || source==invalid_handle){status=co_await last_hresult();break;}
            const auto info=scratch(16);
            bool ready=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetFileSizeEx",{source,info})) &&
                       static_cast<std::uint32_t>(co_await api("kernel32.dll","GetFileTime",{source,0,0,info+8}));
            if(ready && !dat){
                dat=co_await api("kernel32.dll","CreateFileW",{text(dat_path),0xc0000000ULL,0,0,4,0x2,0}); // OPEN_ALWAYS，隱藏
                if(dat==invalid_handle){dat=0;ready=false;}
            }
            std::optional<std::uint64_t> offset;if(ready)offset=co_await seek(dat,0,2);
            if(ready && offset){
                entry.attributes=attributes;entry.size=m.load(GuestAddress{info},64);entry.time=m.load(GuestAddress{info+8},64);entry.offset=*offset;
                const auto copied=co_await copy_bytes(source,dat,entry.size,!(flags&0x40U));
                if(copied.first)status=copied.first;
                else{
                    entry.crc=copied.second;
                    if(!static_cast<std::uint32_t>(co_await api("kernel32.dll","WritePrivateProfileStringW",{section_at,key,text(format_entry(entry)),ini_at})))status=co_await last_hresult();
                }
            }else status=co_await last_hresult();
            (void)co_await api("kernel32.dll","CloseHandle",{source});
            if(status)break;
        }
        if(dat)(void)co_await api("kernel32.dll","CloseHandle",{dat});
        (void)co_await api("kernel32.dll","WritePrivateProfileStringW",{0,0,0,ini_at}); // 寫回快取
        (void)co_await api("kernel32.dll","SetFileAttributesW",{ini_at,0x3}); // 唯讀＋隱藏（與 AddDelBackupEntry 相同）
        co_return status;};
    // 還原備份；wanted 為 nullopt 時還原全部。
    const auto restore_files=[&](std::optional<std::vector<std::u16string>> wanted,std::u16string ini,std::u16string dat_path,std::uint32_t flags)->service_callback::Task<std::uint32_t>{
        const auto section_at=text(u"backup"),ini_at=text(ini),value_at=scratch(2*512),dat_at=text(dat_path);
        std::vector<std::u16string> files;if(wanted)files=std::move(*wanted);else files=co_await section_keys(ini_at,section_at);
        (void)co_await api("kernel32.dll","SetFileAttributesW",{ini_at,0x80});
        const auto forget=[&](std::uint64_t key)->service_callback::Task<std::uint32_t>{
            co_return static_cast<std::uint32_t>(co_await api("kernel32.dll","WritePrivateProfileStringW",{section_at,key,0,ini_at}))?0U:co_await last_hresult();};
        std::uint64_t dat=0;std::uint32_t status=0;
        for(const auto& file:files){
            if(file.empty())continue;const auto key=text(file);
            if(!static_cast<std::uint32_t>(co_await api("kernel32.dll","GetPrivateProfileStringW",{section_at,key,text(u""),value_at,512,ini_at})))continue; // 沒有備份
            auto entry=parse_entry(read_utf16(m,GuestAddress{value_at},512));if(!entry)continue;
            if((flags&0x400U) && entry->count>1){
                // AFSR_USEREFCNT：仍有其他安裝參考，只遞減計數。
                --entry->count;
                if(!static_cast<std::uint32_t>(co_await api("kernel32.dll","WritePrivateProfileStringW",{section_at,key,text(format_entry(*entry)),ini_at}))){status=co_await last_hresult();break;}
                continue;
            }
            if(entry->attributes<0){
                // 原本不存在：刪除安裝後出現的檔案（AFSR_NODELETENEW 時保留）。
                if(!(flags&0x4U)){
                    (void)co_await api("kernel32.dll","SetFileAttributesW",{key,0x80});
                    if(!static_cast<std::uint32_t>(co_await api("kernel32.dll","DeleteFileW",{key}))){
                        const auto error=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetLastError",{}));
                        if(error!=2 && error!=3){status=hresult_win32(error);break;}
                    }
                }
                status=co_await forget(key);if(status)break;
                continue;
            }
            if(!dat){
                dat=co_await api("kernel32.dll","CreateFileW",{dat_at,0x80000000ULL,1,0,3,0,0});
                if(!dat || dat==invalid_handle){dat=0;status=co_await last_hresult();break;}
            }
            if(!(flags&0x40U) && entry->crc){
                // 先驗證備份資料，避免以損壞的內容覆寫目前的檔案。
                const auto start=co_await seek(dat,entry->offset,0);if(!start){status=co_await last_hresult();break;}
                const auto verified=co_await copy_bytes(dat,0,entry->size,true);
                if(verified.first){status=verified.first;break;}
                if(verified.second!=entry->crc){status=hresult_win32(23);break;} // ERROR_CRC
            }
            (void)co_await make_parents(file);
            (void)co_await api("kernel32.dll","SetFileAttributesW",{key,0x80});
            std::u16string target=file;bool delayed=false;
            auto output=co_await api("kernel32.dll","CreateFileW",{key,0x40000000ULL,0,0,2,0x80,0});
            if(!output || output==invalid_handle){
                const auto error=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetLastError",{}));
                if(error!=5 && error!=32 && error!=33){status=hresult_win32(error);break;}
                // 檔案使用中：內容寫到同目錄的暫存檔，重新開機時取代（MOVEFILE_REPLACE_EXISTING｜MOVEFILE_DELAY_UNTIL_REBOOT）。
                const auto folder=parent_folder(file);const auto temporary=scratch(2*260);
                if(!static_cast<std::uint32_t>(co_await api("kernel32.dll","GetTempFileNameW",{text(folder.empty()?std::u16string(u"."):folder),text(u"ADV"),0,temporary}))){
                    status=co_await last_hresult();break;}
                target=read_utf16(m,GuestAddress{temporary},260);delayed=true;
                output=co_await api("kernel32.dll","CreateFileW",{text(target),0x40000000ULL,0,0,2,0x80,0});
                if(!output || output==invalid_handle){status=co_await last_hresult();(void)co_await api("kernel32.dll","DeleteFileW",{text(target)});break;}
            }
            const auto position=co_await seek(dat,entry->offset,0);
            std::uint32_t written=0;
            if(!position)written=co_await last_hresult();else written=(co_await copy_bytes(dat,output,entry->size,false)).first;
            if(!written){const auto times=scratch(8);m.store(GuestAddress{times},64,entry->time);(void)co_await api("kernel32.dll","SetFileTime",{output,0,0,times});}
            (void)co_await api("kernel32.dll","CloseHandle",{output});
            if(!written && delayed && !static_cast<std::uint32_t>(co_await api("kernel32.dll","MoveFileExW",{text(target),key,5})))written=co_await last_hresult();
            if(written){if(delayed)(void)co_await api("kernel32.dll","DeleteFileW",{text(target)});status=written;break;}
            if(!delayed)(void)co_await api("kernel32.dll","SetFileAttributesW",{key,static_cast<std::uint32_t>(entry->attributes)});
            status=co_await forget(key);if(status)break;
        }
        if(dat)(void)co_await api("kernel32.dll","CloseHandle",{dat});
        (void)co_await api("kernel32.dll","WritePrivateProfileStringW",{0,0,0,ini_at});
        if(co_await section_empty(ini_at,section_at)){
            // 已全部還原：刪除備份檔。
            (void)co_await api("kernel32.dll","DeleteFileW",{ini_at});
            (void)co_await api("kernel32.dll","SetFileAttributesW",{dat_at,0x80});(void)co_await api("kernel32.dll","DeleteFileW",{dat_at});
        }else (void)co_await api("kernel32.dll","SetFileAttributesW",{ini_at,0x3});
        co_return status;};
    // INF 安裝區段的 CopyFiles／DelFiles／RenFiles 指到的目的檔完整路徑。
    const auto inf_files=[&](std::u16string inf,std::u16string install)->service_callback::Task<std::pair<std::uint32_t,std::vector<std::u16string>>>{
        using Result=std::pair<std::uint32_t,std::vector<std::u16string>>;std::vector<std::u16string> files;
        const auto opened=co_await api("setupapi.dll","SetupOpenInfFileW",{text(inf),0,2,0});
        if(!opened || opened==invalid_handle){const auto status=co_await last_hresult();co_return Result{status,{}};}
        const auto directive_line=scratch(32),line=scratch(32),buffer=scratch(2*1024); // INFCONTEXT：x86 16、x64 24 位元組
        const auto field=[&](std::uint64_t context,std::uint32_t index)->service_callback::Task<std::u16string>{
            if(!static_cast<std::uint32_t>(co_await api("setupapi.dll","SetupGetStringFieldW",{context,index,buffer,1024,0})))co_return std::u16string{};
            co_return read_utf16(m,GuestAddress{buffer},1024);};
        const auto target_folder=[&](std::u16string copy_section)->service_callback::Task<std::u16string>{
            if(!static_cast<std::uint32_t>(co_await api("setupapi.dll","SetupGetTargetPathW",{opened,0,copy_section.empty()?0:text(copy_section),buffer,1024,0})))co_return std::u16string{};
            auto path=read_utf16(m,GuestAddress{buffer},1024);if(!path.empty() && path.back()!=u'\\')path.push_back(u'\\');co_return path;};
        static constexpr std::array<std::u16string_view,3> directives{{u"CopyFiles",u"DelFiles",u"RenFiles"}};
        for(const auto directive:directives){
            if(!static_cast<std::uint32_t>(co_await api("setupapi.dll","SetupFindFirstLineW",{opened,text(install),text(directive),directive_line})))continue;
            do{
                const auto count=static_cast<std::uint32_t>(co_await api("setupapi.dll","SetupGetFieldCount",{directive_line}));
                for(std::uint32_t index=1;index<=count && files.size()<65536;++index){
                    const auto entry=co_await field(directive_line,index);if(entry.empty())continue;
                    if(entry.front()==u'@'){
                        // 「@檔名」：直接複製到 DefaultDestDir 的單一檔案。
                        if(directive==u"CopyFiles"){const auto folder=co_await target_folder(u"");if(!folder.empty())files.push_back(folder+entry.substr(1));}
                        continue;
                    }
                    const auto folder=co_await target_folder(entry);if(folder.empty())continue;
                    if(!static_cast<std::uint32_t>(co_await api("setupapi.dll","SetupFindFirstLineW",{opened,text(entry),0,line})))continue;
                    do{
                        const auto destination=co_await field(line,1);if(!destination.empty())files.push_back(folder+destination);
                        if(directive==u"RenFiles"){const auto old_name=co_await field(line,2);if(!old_name.empty())files.push_back(folder+old_name);}
                    }while(files.size()<65536 && static_cast<std::uint32_t>(co_await api("setupapi.dll","SetupFindNextLine",{line,line})));
                }
            }while(static_cast<std::uint32_t>(co_await api("setupapi.dll","SetupFindNextMatchLineW",{directive_line,text(directive),directive_line})));
        }
        (void)co_await api("setupapi.dll","SetupCloseInfFile",{opened});
        co_return Result{0U,std::move(files)};};

    // 登錄備份。
    struct BackupItem {char16_t kind{};std::u16string root,subkey,value,raw;};
    struct RegistryRead {std::uint32_t status{},type{};std::vector<std::uint8_t> data;};
    struct RegistryLine {std::u16string root,subkey,value;bool has_value{},deleting{};};
    const auto lower_text=[](std::u16string value){for(auto& c:value)c=unicode_case_unit(c,false);return value;};
    const auto clean_subkey=[](std::u16string value){
        while(!value.empty() && value.front()==u'\\')value.erase(0,1);while(!value.empty() && value.back()==u'\\')value.pop_back();return value;};
    // 根機碼名稱（簡寫或全名，不分大小寫）→ 簡寫與預先定義的 HKEY。
    const auto registry_root=[&](std::u16string_view label)->std::optional<std::pair<std::u16string,std::uint64_t>>{
        struct Root {std::u16string_view short_name,long_name;std::uint32_t value;};
        static constexpr std::array<Root,5> roots{{{u"HKCR",u"HKEY_CLASSES_ROOT",0x80000000U},{u"HKCU",u"HKEY_CURRENT_USER",0x80000001U},
            {u"HKLM",u"HKEY_LOCAL_MACHINE",0x80000002U},{u"HKU",u"HKEY_USERS",0x80000003U},{u"HKCC",u"HKEY_CURRENT_CONFIG",0x80000005U}}};
        const auto wanted=lower_text(std::u16string(label));
        for(const auto& root:roots)
            if(wanted==lower_text(std::u16string(root.short_name)) || wanted==lower_text(std::u16string(root.long_name)))
                return std::pair<std::u16string,std::uint64_t>{std::u16string(root.short_name),x86_?std::uint64_t{root.value}:0xffffffff00000000ULL|root.value};
        return std::nullopt;};
    const auto entry_name=[&](char16_t kind,const std::u16string& root_name,const std::u16string& subkey,const std::u16string& value_name){
        std::u16string out(1,kind);out+=u',';out+=root_name;out+=u',';out+=unsigned_number(subkey.size());out+=u',';out+=subkey;out+=u',';out+=value_name;return out;};
    const auto parse_item=[](const std::u16string& raw)->std::optional<BackupItem>{
        if(raw.size()<2 || raw[1]!=u',')return std::nullopt;BackupItem item;item.kind=raw[0];item.raw=raw;
        if(item.kind!=u'V' && item.kind!=u'K' && item.kind!=u'S' && item.kind!=u'P')return std::nullopt;
        const auto first=raw.find(u',',2);if(first==raw.npos)return std::nullopt;item.root=raw.substr(2,first-2);
        const auto second=raw.find(u',',first+1);if(second==raw.npos)return std::nullopt;
        std::size_t length=0;
        for(auto i=first+1;i<second;++i){if(raw[i]<u'0' || raw[i]>u'9' || length>100000)return std::nullopt;length=length*10+static_cast<std::size_t>(raw[i]-u'0');}
        if(second+1+length>=raw.size() || raw[second+1+length]!=u',')return std::nullopt;
        item.subkey=raw.substr(second+1,length);item.value=raw.substr(second+2+length);return item;};
    // 讀取值：status 0 存在、2 機碼或值不存在、其他為錯誤。
    const auto reg_read=[&](std::uint64_t root,std::u16string subkey,std::u16string value_name)->service_callback::Task<RegistryRead>{
        RegistryRead result;const auto cell=scratch(8),type_at=scratch(4),size_at=scratch(4);
        result.status=static_cast<std::uint32_t>(co_await api("advapi32.dll","RegOpenKeyExW",{root,text(subkey),0,0x20019,cell}));
        if(result.status)co_return result;
        const auto key=m.load(GuestAddress{cell},bits);const auto value_at=text(value_name);
        result.status=static_cast<std::uint32_t>(co_await api("advapi32.dll","RegQueryValueExW",{key,value_at,0,type_at,0,size_at}));
        if(!result.status){
            const auto size=static_cast<std::uint32_t>(m.load(GuestAddress{size_at},32));
            if(size>(16U<<20))result.status=8; // ERROR_NOT_ENOUGH_MEMORY
            else{
                const auto data=scratch(size);
                result.status=static_cast<std::uint32_t>(co_await api("advapi32.dll","RegQueryValueExW",{key,value_at,0,type_at,data,size_at}));
                if(!result.status){
                    result.type=static_cast<std::uint32_t>(m.load(GuestAddress{type_at},32));
                    result.data.resize(std::min<std::uint32_t>(size,static_cast<std::uint32_t>(m.load(GuestAddress{size_at},32))));m.read(GuestAddress{data},result.data);
                }
            }
        }
        (void)co_await api("advapi32.dll","RegCloseKey",{key});
        co_return result;};
    const auto reg_exists=[&](std::uint64_t root,std::u16string subkey)->service_callback::Task<std::uint32_t>{
        const auto cell=scratch(8);const auto status=static_cast<std::uint32_t>(co_await api("advapi32.dll","RegOpenKeyExW",{root,text(subkey),0,0x20019,cell}));
        if(!status)(void)co_await api("advapi32.dll","RegCloseKey",{m.load(GuestAddress{cell},bits)});
        co_return status;};
    const auto create_key=[&](std::uint64_t root,std::u16string subkey)->service_callback::Task<std::uint32_t>{
        const auto cell=scratch(8);const auto status=static_cast<std::uint32_t>(co_await api("advapi32.dll","RegCreateKeyExW",{root,text(subkey),0,0,0,0xf003f,0,cell,0}));
        if(!status)(void)co_await api("advapi32.dll","RegCloseKey",{m.load(GuestAddress{cell},bits)});
        co_return status;};
    // 機碼的值名稱（values）或子機碼名稱。
    const auto names_of=[&](std::uint64_t root,std::u16string subkey,bool values)->service_callback::Task<std::vector<std::u16string>>{
        std::vector<std::u16string> out;const auto cell=scratch(8);
        if(static_cast<std::uint32_t>(co_await api("advapi32.dll","RegOpenKeyExW",{root,text(subkey),0,0x20019,cell})))co_return out;
        const auto key=m.load(GuestAddress{cell},bits);const auto buffer=scratch(2*16384),length=scratch(4);
        for(std::uint32_t index=0;index<65536;++index){
            m.store(GuestAddress{length},32,16384);
            const auto status=static_cast<std::uint32_t>(values?co_await api("advapi32.dll","RegEnumValueW",{key,index,buffer,length,0,0,0,0})
                                                               :co_await api("advapi32.dll","RegEnumKeyExW",{key,index,buffer,length,0,0,0,0}));
            if(status)break;
            out.push_back(read_utf16_counted(m,GuestAddress{buffer},static_cast<std::size_t>(std::min<std::uint64_t>(m.load(GuestAddress{length},32),16383))));
        }
        (void)co_await api("advapi32.dll","RegCloseKey",{key});
        co_return out;};
    // 備份項目：(標頭, 原資料)。
    const auto backup_read=[&](std::uint64_t backup,std::u16string raw)->service_callback::Task<std::optional<std::pair<std::uint32_t,std::vector<std::uint8_t>>>>{
        const auto stored=co_await reg_read(backup,u"",raw);
        if(stored.status || stored.data.size()<4)co_return std::nullopt;
        const auto header=std::uint32_t{stored.data[0]}|(std::uint32_t{stored.data[1]}<<8)|(std::uint32_t{stored.data[2]}<<16)|(std::uint32_t{stored.data[3]}<<24);
        co_return std::pair<std::uint32_t,std::vector<std::uint8_t>>{header,std::vector<std::uint8_t>(stored.data.begin()+4,stored.data.end())};};
    const auto backup_write=[&](std::uint64_t backup,std::u16string raw,std::uint32_t header,std::vector<std::uint8_t> data)->service_callback::Task<std::uint32_t>{
        std::vector<std::uint8_t> blob(4+data.size());for(unsigned i=0;i<4;++i)blob[i]=static_cast<std::uint8_t>(header>>(8*i));
        std::copy(data.begin(),data.end(),blob.begin()+4);const auto buffer=scratch(blob.size());m.write(GuestAddress{buffer},blob);
        co_return hresult_win32(static_cast<std::uint32_t>(co_await api("advapi32.dll","RegSetValueExW",{backup,text(raw),0,3,buffer,blob.size()})));};
    const auto backup_items=[&](std::uint64_t backup)->service_callback::Task<std::vector<BackupItem>>{
        std::vector<BackupItem> out;for(const auto& raw:co_await names_of(backup,u"",true))if(auto item=parse_item(raw))out.push_back(std::move(*item));co_return out;};
    // 項目的子機碼等於 subkey 或在其底下（subkey 不可為空）。
    const auto under=[&](const BackupItem& item,const std::u16string& root_name,const std::u16string& subkey){
        if(subkey.empty() || item.root!=root_name)return false;const auto path=lower_text(item.subkey),base=lower_text(subkey);
        return path==base || (path.size()>base.size() && path.starts_with(base) && path[base.size()]==u'\\');};
    const auto save_value=[&](std::uint64_t backup,std::u16string root_name,std::uint64_t root,std::u16string subkey,std::u16string value_name)->service_callback::Task<std::uint32_t>{
        const auto raw=entry_name(u'V',root_name,subkey,value_name);if((co_await backup_read(backup,raw)).has_value())co_return 0U;
        const auto current=co_await reg_read(root,subkey,value_name);
        if(current.status && current.status!=2)co_return hresult_win32(current.status);
        co_return co_await backup_write(backup,raw,current.status?0xffffffffU:current.type,current.data);};
    const auto save_presence=[&](std::uint64_t backup,std::u16string root_name,std::uint64_t root,std::u16string subkey)->service_callback::Task<std::uint32_t>{
        if(subkey.empty())co_return 0U;const auto marker=entry_name(u'P',root_name,subkey,u"");if((co_await backup_read(backup,marker)).has_value())co_return 0U;
        const auto exists=co_await reg_exists(root,subkey);if(exists && exists!=2)co_return hresult_win32(exists);
        co_return co_await backup_write(backup,marker,exists?0xffffffffU:0U,{});};
    // 整個機碼：recurse 時記 K、子機碼 S 與全部的值 V；否則記 P 與本身的值。標記最後寫入，中斷的備份可以重做。
    const auto save_tree=[&](std::uint64_t backup,std::u16string root_name,std::uint64_t root,std::u16string subkey,bool recurse)->service_callback::Task<std::uint32_t>{
        if(subkey.empty())co_return e_invalidarg; // 不備份整個根機碼
        const auto marker=entry_name(recurse?u'K':u'P',root_name,subkey,u"");if((co_await backup_read(backup,marker)).has_value())co_return 0U;
        const auto exists=co_await reg_exists(root,subkey);if(exists && exists!=2)co_return hresult_win32(exists);
        std::uint32_t status=0;
        if(!exists){
            std::vector<std::u16string> pending{subkey};
            for(std::size_t index=0;index<pending.size() && !status;++index){
                const auto path=pending[index];
                if(index){status=co_await backup_write(backup,entry_name(u'S',root_name,path,u""),0,{});if(status)break;}
                for(const auto& value_name:co_await names_of(root,path,true)){status=co_await save_value(backup,root_name,root,path,value_name);if(status)break;}
                if(recurse && !status)for(const auto& child:co_await names_of(root,path,false))if(pending.size()<4096)pending.push_back(path+u"\\"+child);
            }
        }
        if(!status)status=co_await backup_write(backup,marker,exists?0xffffffffU:0U,{});
        co_return status;};
    // 還原（apply）或只刪除（ARSR_REMOVREGBKDATA）備份項目；還原失敗的項目留在備份機碼。順序：K（淺到深）、S、V、P（深到淺）。
    const auto restore_items=[&](std::uint64_t backup,std::vector<BackupItem> items,bool apply)->service_callback::Task<std::uint32_t>{
        const auto rank=[](char16_t kind){return kind==u'K'?0:kind==u'S'?1:kind==u'V'?2:3;};
        std::stable_sort(items.begin(),items.end(),[&](const BackupItem& a,const BackupItem& b){
            if(rank(a.kind)!=rank(b.kind))return rank(a.kind)<rank(b.kind);
            return a.kind==u'P'?a.subkey.size()>b.subkey.size():a.subkey.size()<b.subkey.size();});
        std::uint32_t status=0;
        for(const auto& item:items){
            bool done=true;
            if(apply){
                const auto root=registry_root(item.root);const auto stored=co_await backup_read(backup,item.raw);
                if(!root || !stored)continue;
                const bool absent=stored->first==0xffffffffU;const auto handle=root->second;std::uint32_t error=0;
                if(item.kind==u'K'){
                    if(item.subkey.empty())continue;
                    error=static_cast<std::uint32_t>(co_await api("advapi32.dll","RegDeleteTreeW",{handle,text(item.subkey)}));if(error==2)error=0;
                    if(!error && !absent)error=co_await create_key(handle,item.subkey);
                }else if(item.kind==u'S')error=co_await create_key(handle,item.subkey);
                else if(item.kind==u'V'){
                    if(absent){error=static_cast<std::uint32_t>(co_await api("advapi32.dll","RegDeleteKeyValueW",{handle,text(item.subkey),text(item.value)}));if(error==2)error=0;}
                    else{
                        const auto cell=scratch(8);
                        error=static_cast<std::uint32_t>(co_await api("advapi32.dll","RegCreateKeyExW",{handle,text(item.subkey),0,0,0,0xf003f,0,cell,0}));
                        if(!error){
                            const auto key=m.load(GuestAddress{cell},bits);const auto& data=stored->second;const auto buffer=scratch(data.size());m.write(GuestAddress{buffer},data);
                            error=static_cast<std::uint32_t>(co_await api("advapi32.dll","RegSetValueExW",{key,text(item.value),0,stored->first,buffer,data.size()}));
                            (void)co_await api("advapi32.dll","RegCloseKey",{key});
                        }
                    }
                }else if(absent && !item.subkey.empty()){
                    error=static_cast<std::uint32_t>(co_await api("advapi32.dll","RegDeleteTreeW",{handle,text(item.subkey)}));if(error==2)error=0;
                }
                if(error){if(!status)status=hresult_win32(error);done=false;}
            }
            if(done)(void)co_await api("advapi32.dll","RegDeleteValueW",{backup,text(item.raw)});
        }
        co_return status;};
    // INF 的登錄行（ARSR_REGSECTION 時區段本身就是登錄區段）。
    const auto inf_registry=[&](std::u16string inf,std::u16string install,bool direct)->service_callback::Task<std::pair<std::uint32_t,std::vector<RegistryLine>>>{
        using Result=std::pair<std::uint32_t,std::vector<RegistryLine>>;std::vector<RegistryLine> lines;
        const auto opened=co_await api("setupapi.dll","SetupOpenInfFileW",{text(inf),0,2,0});
        if(!opened || opened==invalid_handle){const auto status=co_await last_hresult();co_return Result{status,{}};}
        const auto directive_line=scratch(32),line=scratch(32),buffer=scratch(2*1024);
        const auto field=[&](std::uint64_t context,std::uint32_t index)->service_callback::Task<std::u16string>{
            if(!static_cast<std::uint32_t>(co_await api("setupapi.dll","SetupGetStringFieldW",{context,index,buffer,1024,0})))co_return std::u16string{};
            co_return read_utf16(m,GuestAddress{buffer},1024);};
        std::vector<std::pair<std::u16string,bool>> sections; // (登錄區段, 是否 DelReg)
        static constexpr std::array<std::u16string_view,2> registry_directives{{u"AddReg",u"DelReg"}};
        if(direct)sections.emplace_back(install,false);
        else for(const auto directive:registry_directives){
            if(!static_cast<std::uint32_t>(co_await api("setupapi.dll","SetupFindFirstLineW",{opened,text(install),text(directive),directive_line})))continue;
            do{
                const auto count=static_cast<std::uint32_t>(co_await api("setupapi.dll","SetupGetFieldCount",{directive_line}));
                for(std::uint32_t index=1;index<=count && sections.size()<1024;++index){
                    auto entry=co_await field(directive_line,index);if(!entry.empty())sections.emplace_back(std::move(entry),directive==u"DelReg");}
            }while(static_cast<std::uint32_t>(co_await api("setupapi.dll","SetupFindNextMatchLineW",{directive_line,text(directive),directive_line})));
        }
        for(const auto& section_entry:sections){
            if(!static_cast<std::uint32_t>(co_await api("setupapi.dll","SetupFindFirstLineW",{opened,text(section_entry.first),0,line})))continue;
            do{
                RegistryLine entry;entry.root=co_await field(line,1);entry.subkey=clean_subkey(co_await field(line,2));entry.deleting=section_entry.second;
                entry.has_value=static_cast<std::uint32_t>(co_await api("setupapi.dll","SetupGetFieldCount",{line}))>=3;
                if(entry.has_value)entry.value=co_await field(line,3);
                if(!entry.root.empty())lines.push_back(std::move(entry));
            }while(lines.size()<65536 && static_cast<std::uint32_t>(co_await api("setupapi.dll","SetupFindNextLine",{line,line})));
        }
        (void)co_await api("setupapi.dll","SetupCloseInfFile",{opened});
        co_return Result{0U,std::move(lines)};};

    if(name.starts_with("FileSaveRestoreOnINF")){
        // (hWnd, pszTitle, pszINF, pszSection, pszBackupDir, pszBaseBackupFile, dwFlags)：區段省略且 AFSR_RESTORE 時還原全部。
        const auto flags=static_cast<std::uint32_t>(call(6));
        const auto paths=co_await backup_paths(str_at(call(4)),str_at(call(5)));if(!paths)co_return finish(e_invalidarg);
        const auto install=str_at(call(3));
        if((flags&1U) && (install.empty() || (flags&0x100U)))co_return finish(co_await restore_files(std::nullopt,paths->first,paths->second,flags));
        if(!call(2))co_return finish(e_invalidarg);
        auto collected=co_await inf_files(str_at(call(2)),install.empty()?std::u16string(u"DefaultInstall"):install);if(collected.first)co_return finish(collected.first);
        if(flags&1U)co_return finish(co_await restore_files(std::move(collected.second),paths->first,paths->second,flags));
        co_return finish(co_await save_files(std::move(collected.second),paths->first,paths->second,flags));
    }
    if(name.starts_with("FileSaveRestore")){
        // (hDlg, lpFileList, lpDir, lpBaseName, dwFlags)：還原時清單可省略（全部）。
        const auto flags=static_cast<std::uint32_t>(call(4));
        const auto paths=co_await backup_paths(str_at(call(2)),str_at(call(3)));if(!paths)co_return finish(e_invalidarg);
        if(flags&1U){
            std::optional<std::vector<std::u16string>> wanted;if(call(1) && !(flags&0x100U))wanted=file_list(call(1));
            co_return finish(co_await restore_files(std::move(wanted),paths->first,paths->second,flags));
        }
        if(!call(1))co_return finish(e_invalidarg);
        co_return finish(co_await save_files(file_list(call(1)),paths->first,paths->second,flags));
    }
    if(name.starts_with("RebootCheckOnInstall")){
        // (hwnd, pszINF, pszSec, dwReserved)：區段省略時為 DefaultInstall。
        if(!call(1))co_return finish(e_invalidarg);
        auto install=str_at(call(2));if(install.empty())install=u"DefaultInstall";
        const auto collected=co_await inf_files(str_at(call(1)),install);if(collected.first)co_return finish(collected.first);
        for(const auto& file:collected.second){
            const auto key=text(file);
            if(static_cast<std::uint32_t>(co_await api("kernel32.dll","GetFileAttributesW",{key}))==0xffffffffU)continue;
            const auto handle=co_await api("kernel32.dll","CreateFileW",{key,0x40000000ULL,0,0,3,0,0});
            if(handle && handle!=invalid_handle){(void)co_await api("kernel32.dll","CloseHandle",{handle});continue;}
            const auto error=static_cast<std::uint32_t>(co_await api("kernel32.dll","GetLastError",{}));
            if(error==32 || error==33)co_return finish(0); // 使用中：安裝需要重新開機
        }
        co_return finish(1);
    }
    if(name.starts_with("RegSaveRestoreOnINF")){
        // (hWnd, pszTitle, pszINF, pszSection, hHKLMBackKey, hHKCUBackKey, dwFlags)
        const auto flags=static_cast<std::uint32_t>(call(6));const auto machine_backup=call(4),user_backup=call(5);
        const bool undo=(flags&0x1001U)!=0;const auto install=str_at(call(3));
        if(install.empty()){
            // 沒有區段：還原（或刪除）兩個備份機碼的全部項目。
            if(!undo)co_return finish(e_invalidarg);std::uint32_t result=0;
            for(const auto backup:{machine_backup,user_backup})
                if(backup){const auto outcome=co_await restore_items(backup,co_await backup_items(backup),(flags&1U)!=0);if(!result)result=outcome;}
            co_return finish(result);
        }
        if(!call(2))co_return finish(e_invalidarg);
        const auto collected=co_await inf_registry(str_at(call(2)),install,(flags&0x80U)!=0);if(collected.first)co_return finish(collected.first);
        std::uint32_t status=0;
        if(undo){
            for(const auto backup:{machine_backup,user_backup}){
                if(!backup)continue;std::map<std::u16string,BackupItem> selected;
                for(auto& item:co_await backup_items(backup))
                    for(const auto& line:collected.second){
                        const auto root=registry_root(line.root);if(!root)continue;
                        if((root->first==u"HKCU"?user_backup:machine_backup)!=backup)continue;
                        bool match=false;
                        if(line.has_value)match=item.kind==u'V' && item.root==root->first && lower_text(item.subkey)==lower_text(line.subkey) && lower_text(item.value)==lower_text(line.value);
                        else if(line.deleting)match=item.kind!=u'P' && under(item,root->first,line.subkey);
                        else match=item.kind==u'P' && item.root==root->first && lower_text(item.subkey)==lower_text(line.subkey);
                        if(match){selected.emplace(item.raw,item);break;}
                    }
                std::vector<BackupItem> chosen;for(auto& entry:selected)chosen.push_back(std::move(entry.second));
                const auto outcome=co_await restore_items(backup,std::move(chosen),(flags&1U)!=0);if(!status)status=outcome;
            }
            co_return finish(status);
        }
        for(const auto& line:collected.second){
            const auto root=registry_root(line.root);if(!root)continue; // HKR 等不處理
            const auto backup=root->first==u"HKCU"?user_backup:machine_backup;if(!backup)continue;
            std::uint32_t outcome=0;
            if(line.has_value)outcome=co_await save_value(backup,root->first,root->second,line.subkey,line.value);
            else if(line.deleting)outcome=line.subkey.empty()?0U:co_await save_tree(backup,root->first,root->second,line.subkey,true);
            else outcome=co_await save_presence(backup,root->first,root->second,line.subkey);
            if(outcome){status=outcome;break;}
        }
        co_return finish(status);
    }
    if(name.starts_with("RegSaveRestore")){
        // (hWnd, pszTitleString, hkBckupKey, pcszRootKey, pcszSubKey, pcszValueName, dwFlags)：值名稱 NULL 時是整個機碼。
        const auto backup=call(2);const auto flags=static_cast<std::uint32_t>(call(6));if(!backup || !call(3))co_return finish(e_invalidarg);
        const auto root=registry_root(str_at(call(3)));if(!root)co_return finish(e_invalidarg);
        const auto subkey=clean_subkey(str_at(call(4)));const bool single=call(5)!=0;const auto value_name=str_at(call(5));
        if(flags&0x1001U){
            std::vector<BackupItem> selected;
            for(auto& item:co_await backup_items(backup)){
                const bool match=single?item.kind==u'V' && item.root==root->first && lower_text(item.subkey)==lower_text(subkey) && lower_text(item.value)==lower_text(value_name)
                                      :under(item,root->first,subkey);
                if(match)selected.push_back(std::move(item));
            }
            co_return finish(co_await restore_items(backup,std::move(selected),(flags&1U)!=0));
        }
        if(single)co_return finish(co_await save_value(backup,root->first,root->second,subkey,value_name));
        co_return finish(co_await save_tree(backup,root->first,root->second,subkey,!(flags&0x20U)));
    }
    if(name.starts_with("RegRestoreAll")){
        // (hWnd, pszTitleString, hkBckupKey)
        if(!call(2))co_return finish(e_invalidarg);
        co_return finish(co_await restore_items(call(2),co_await backup_items(call(2)),true));
    }
    // UserInstStubWrapper／UserUnInstStubWrapper(hwnd, hInstance, pszParms＝元件 GUID, nShow)
    const auto component=str_at(call(2));if(component.empty())co_return finish(e_invalidarg);
    const auto component_key=u"Software\\Microsoft\\Active Setup\\Installed Components\\"+component;
    if(co_await reg_exists(local_machine,component_key))co_return finish(e_fail);
    const auto stub=co_await reg_read(local_machine,component_key,u"RealStubPath");
    std::u16string command;
    if(!stub.status && (stub.type==1 || stub.type==2))
        for(std::size_t i=0;i+1<stub.data.size();i+=2)command.push_back(static_cast<char16_t>(stub.data[i]|(stub.data[i+1]<<8)));
    while(!command.empty() && command.back()==0)command.pop_back();
    if(command.empty())co_return finish(0);
    if(stub.type==2){
        const auto expanded=scratch(2*32768);
        const auto length=static_cast<std::uint32_t>(co_await api("kernel32.dll","ExpandEnvironmentStringsW",{text(command),expanded,32768}));
        if(length && length<=32768)command=read_utf16(m,GuestAddress{expanded},32768);
    }
    const unsigned startup_size=x86_?68U:104U;const auto startup=scratch(startup_size),process=scratch(4*unit);
    m.store(GuestAddress{startup},32,startup_size);
    if(!static_cast<std::uint32_t>(co_await api("kernel32.dll","CreateProcessW",{0,text(command),0,0,0,0,0,0,startup,process}))){const auto status=co_await last_hresult();co_return finish(status);}
    const auto process_handle=m.load(GuestAddress{process},bits);
    (void)co_await api("kernel32.dll","CloseHandle",{m.load(GuestAddress{process+unit},bits)});
    (void)co_await api("kernel32.dll","WaitForSingleObject",{process_handle,0xffffffffULL});
    (void)co_await api("kernel32.dll","CloseHandle",{process_handle});
    co_return finish(0);
}
