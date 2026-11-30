// 已取得沙箱資源目錄鎖。讀寫單一版本的完整列集合，程序中止時由舊版或新版接續。
namespace {
template<class T,class R> T route_field(const R& row,unsigned offset){
    T value;std::memcpy(&value,row.data()+offset,sizeof(value));return value;
}
template<class R,class T> void route_put(R& row,unsigned offset,T value){std::memcpy(row.data()+offset,&value,sizeof(value));}

template<class Record> unsigned read_netio_records(int directory,std::vector<Record>& saved,std::size_t limit=65536){
    static_assert(std::is_trivially_copyable_v<Record>);
    StackDirectory fd{::openat(directory,"entries",O_RDONLY|O_CLOEXEC|O_NOFOLLOW)};
    if(fd.fd<0)return errno==ENOENT?0:31;
    struct stat info{};
    if(::fstat(fd.fd,&info) || !S_ISREG(info.st_mode) || info.st_size<0 ||
       static_cast<std::uint64_t>(info.st_size)%sizeof(Record) || static_cast<std::uint64_t>(info.st_size)/sizeof(Record)>limit)return 13;
    saved.resize(static_cast<std::size_t>(info.st_size)/sizeof(Record));
    auto bytes=std::as_writable_bytes(std::span(saved));
    while(!bytes.empty()){
        const auto n=::read(fd.fd,bytes.data(),bytes.size());
        if(n<0 && errno==EINTR)continue;
        if(n<=0)return 13;
        bytes=bytes.subspan(static_cast<std::size_t>(n));
    }
    return 0;
}
template<class Record> unsigned write_netio_records(int directory,const std::vector<Record>& records,std::size_t limit=65536){
    static_assert(std::is_trivially_copyable_v<Record>);
    if(records.empty())return ::unlinkat(directory,"entries",0)==0 || errno==ENOENT?0:31;
    if(records.size()>limit)return 8;
    StackDirectory temp{::openat(directory,"entries.tmp",O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW|O_CLOEXEC,0600)};
    if(temp.fd<0)return 31;
    auto bytes=std::as_bytes(std::span(records));
    while(!bytes.empty()){
        const auto n=::write(temp.fd,bytes.data(),bytes.size());
        if(n<0 && errno==EINTR)continue;
        if(n<=0)return 31;
        bytes=bytes.subspan(static_cast<std::size_t>(n));
    }
    return ::renameat(directory,"entries.tmp",directory,"entries")==0?0:31;
}
}
