// Advpack 刪除樹只經客體檔案系統。列舉時保留目錄控制代碼，避免其他客體操作在中途替換目錄。
namespace {
namespace advpack_delnode {
constexpr std::uint32_t only_if_empty=1, keep_subdirectories=2, keep_directory=4, allow_unc=8;

std::uint32_t decimal_flags(std::u16string_view text){
    auto at=text.find_first_not_of(u" \t");
    if(at==text.npos)return 0;
    const bool negative=text[at]==u'-';
    if(negative || text[at]==u'+')++at;
    std::uint32_t value=0;
    const auto limit=negative?0x80000000U:0x7fffffffU;
    for(;at<text.size() && text[at]>=u'0' && text[at]<=u'9';++at){
        const auto digit=static_cast<unsigned>(text[at]-u'0');
        if(value>(limit-digit)/10){value=limit;break;}
        value=value*10+digit;
    }
    return negative?0U-value:value;
}

bool erase(ReadOnlyFiles& files,std::u16string path,std::uint32_t flags){
    const auto type=windows_dos_path_type(path);
    const bool unc=type==WindowsDosPathType::UncAbsolute;
    if((!unc && type!=WindowsDosPathType::DriveAbsolute) || (unc && !(flags&allow_unc)))return false;
    const auto root=unc?windows_unc_root_length(path):3U;
    while(path.size()>root && path.back()==u'\\')path.pop_back();
    if(path.size()<=root || path.find_first_of(u"<>\"|:*?",root)!=path.npos)return false;
    const auto key=fold(path);
    if(key==fold(windows_directory) || key==fold(windows_system_directory) || key==fold(windows_wow64_directory))return false;

    constexpr auto directory=0x10U,reparse=0x400U;
    // OPEN_REPARSE_POINT 與 BACKUP_SEMANTICS 取得目錄自身。分享讀寫，走訪期間不分享刪除。
    const auto pin=[&](const std::string& name){
        auto opened=files.open_host(name,0x80U,3,0x02200000U,3);
        if(opened.error || (opened.metadata.attributes&(directory|reparse))!=directory)opened.file.reset();
        return opened.file;
    };
    std::vector<std::shared_ptr<HostFile>> parents;
    for(auto slash=path.find(u'\\',root+(unc?1:0));slash!=path.npos;slash=path.find(u'\\',slash+1)){
        auto parent=pin(utf16_to_utf8(path.substr(0,slash)));
        if(!parent)return false;
        parents.push_back(std::move(parent));
    }
    const auto remove=[&](const std::string& name,const FileMetadata& info){
        const bool is_directory=info.attributes&directory;
        const auto error=files.remove(name,is_directory);
        if(!error)return true;
        if(error!=5 || !(info.attributes&1U))return false;
        // 僅在唯讀屬性妨礙刪除時才變更；若後續遇到共用衝突，保留原屬性。
        const auto attributes=info.attributes&0x31b7U;
        if(files.set_attributes(name,attributes&~1U))return false;
        if(!files.remove(name,is_directory))return true;
        (void)files.set_attributes(name,attributes);return false;
    };
    struct Folder {
        std::string name;
        FileMetadata info;
        std::shared_ptr<HostFile> handle;
        std::vector<DirectoryEntry> entries;
        std::size_t next{};
        bool keep{};
    };
    std::vector<Folder> stack;
    const auto descend=[&](const std::string& name,const FileMetadata& info,bool keep){
        auto handle=pin(name);
        if(!handle)return false;
        const auto pinned=handle->information();
        if(pinned.error || pinned.metadata.id!=info.id || pinned.metadata.device!=info.device)return false;
        auto listing=files.list(name);
        if(listing.error)return false;
        stack.push_back({name,info,std::move(handle),std::move(listing.entries),0,keep});
        return true;
    };
    const auto name=utf16_to_utf8(path);
    const auto first=files.information(name);
    if(first.error)return false;
    if(!(first.metadata.attributes&directory))return remove(name,first.metadata);
    // 空目錄測試直接交給 VFS 的原子空目錄刪除，優先於保留目錄旗標。
    if(flags&only_if_empty)return remove(name,first.metadata);
    if(first.metadata.attributes&reparse)return (flags&keep_directory) || remove(name,first.metadata);
    if(!descend(name,first.metadata,flags&keep_directory))return false;
    while(!stack.empty()){
        auto& folder=stack.back();
        if(folder.next==folder.entries.size()){
            folder.handle.reset();
            if(!folder.keep && !remove(folder.name,folder.info))return false;
            stack.pop_back();continue;
        }
        const auto& entry=folder.entries[folder.next++];
        // 客體路徑分隔字元不可以由宿主檔名帶入子路徑。
        if(entry.name.empty() || entry.name=="." || entry.name==".." || entry.name.find_first_of("/\\:")!=entry.name.npos)return false;
        const bool is_directory=entry.metadata.attributes&directory;
        if(is_directory && (flags&keep_subdirectories)){folder.keep=true;continue;}
        const auto child=folder.name+"\\"+entry.name;
        if(is_directory && !(entry.metadata.attributes&reparse)){
            if(!descend(child,entry.metadata,false))return false;
        }else if(!remove(child,entry.metadata))return false;
    }
    return true;
}
}
}
