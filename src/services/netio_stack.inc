// 每個沙箱的驅動程式都看見同一組增刪。名稱含介面身分及索引，避免索引被其他介面重用。
namespace {
std::string stack_interface_key(const NetworkInterface& item){
    std::string key=std::to_string(item.index)+"-";
    for(auto byte:interface_guid(item)){
        constexpr char hex[]="0123456789abcdef";
        key.push_back(hex[byte>>4]);key.push_back(hex[byte&15]);
    }
    return key;
}

struct StackDirectory {
    int fd;
    ~StackDirectory(){if(fd>=0)::close(fd);}
};

std::uint32_t stack_rows(int directory,const NetworkConfiguration& config,iphelper::InterfaceStack& edges){
    std::map<std::string,std::uint32_t,std::less<>> indices;
    for(const auto& item:config.interfaces)indices.emplace(stack_interface_key(item),item.index);
    const int reader=::dup(directory);
    if(reader<0)return 8;
    DIR* entries=::fdopendir(reader);
    if(!entries){::close(reader);return 8;}
    struct Close {DIR* dir;~Close(){::closedir(dir);}} close{entries};
    for(;;){
        errno=0;
        const auto entry=::readdir(entries);
        if(!entry)return errno?31:0;
        const std::string_view name(entry->d_name);
        if(name.empty() || (name.front()!='+' && name.front()!='-'))continue;
        const auto separator=name.find('.');
        if(separator==name.npos)continue;
        const auto upper=indices.find(name.substr(1,separator-1));
        const auto lower=indices.find(name.substr(separator+1));
        if(upper==indices.end() || lower==indices.end()){
            if(::unlinkat(directory,entry->d_name,0)<0 && errno!=ENOENT)return 31;
            continue;
        }
        const auto edge=std::pair{upper->second,lower->second};
        if(name.front()=='+')edges.insert(edge);
        else edges.erase(edge);
    }
}

std::uint32_t change_stack(int directory,const NetworkInterface& upper,const NetworkInterface& lower,bool native,bool present){
    const auto key=stack_interface_key(upper)+"."+stack_interface_key(lower);
    const auto added="+"+key,hidden="-"+key;
    if(present==native){
        for(const auto* path:{&added,&hidden})
            if(::unlinkat(directory,path->c_str(),0)<0 && errno!=ENOENT)return 8;
        return 0;
    }
    const auto& desired=present?added:hidden;
    const auto& previous=present?hidden:added;
    if(::renameat(directory,previous.c_str(),directory,desired.c_str())==0)return 0;
    if(errno!=ENOENT)return 8;
    StackDirectory marker{::openat(directory,desired.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600)};
    return marker.fd>=0 || errno==EEXIST?0:8;
}
}
