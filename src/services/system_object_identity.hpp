#pragma once
#include "shared_file_lock.hpp"
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <map>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <cerrno>
#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace x64arm::detail {
// object_metadata 系列的 handle／pointer 計數要掃描同類全部 handle。列舉本程序全部 handle（系統控制代碼快照）只需要
// 存取權、身分與系統鍵，若逐一計數會變成 O(N²)：FH6 開機累積上萬個事件／號誌時，每次 NtQuerySystemInformation(16)
// 約 400 ms。ObjectCountsSkipped 範圍內略過計數（handles／pointers 不代表實際值，呼叫端不得使用）。
inline thread_local bool object_metadata_counts_skipped=false;
struct ObjectCountsSkipped {
    bool previous{object_metadata_counts_skipped};
    ObjectCountsSkipped() noexcept {object_metadata_counts_skipped=true;}
    ~ObjectCountsSkipped(){object_metadata_counts_skipped=previous;}
    ObjectCountsSkipped(const ObjectCountsSkipped&)=delete;ObjectCountsSkipped& operator=(const ObjectCountsSkipped&)=delete;
};
// ObjectTypeIndex 是本虛擬平台的目錄索引，NtQueryObject 與系統快照共用。新型別一律加在最後，既有索引與跨程序紀錄不變。
inline constexpr std::array<std::u16string_view,23> system_object_types{
    u"Process",u"Thread",u"File",u"Token",u"PowerRequest",u"Job",u"IoCompletion",u"Section",
    u"Key",u"Event",u"Semaphore",u"Timer",u"WaitCompletionPacket",u"Mutant",u"Directory",u"TmTx",u"SymbolicLink",u"Composition",u"DebugObject",
    u"UserApcReserve",u"IoCompletionReserve",u"DxgkSharedResource",u"DxgkSharedSyncObject"};
inline std::uint16_t system_object_type_index(std::u16string_view type){
    for(std::size_t n=0;n<system_object_types.size();++n)if(system_object_types[n]==type)return static_cast<std::uint16_t>(n+2);
    return 0;
}
inline std::string object_key(std::uint16_t type,char kind,std::initializer_list<std::uint64_t> words){
    std::string key;key.push_back(static_cast<char>(type));key.push_back(kind);
    for(auto word:words)for(unsigned n=0;n<8;++n)key.push_back(static_cast<char>(word>>(n*8)));
    return key;
}
inline std::string descriptor_object_key(std::uint16_t type,int descriptor){
#if !defined(_WIN32)
    struct stat info{};if(descriptor>=0 && !::fstat(descriptor,&info))
        return object_key(type,'d',{static_cast<std::uint64_t>(info.st_dev),static_cast<std::uint64_t>(info.st_ino)});
#else
    (void)type;(void)descriptor;
#endif
    return {};
}
// 私有 session journal 將完整物件身分映到不透明的客體 Object 值。
// 不截斷／雜湊宿主指標；相同物件跨程序、跨位元數仍取得相同值。
// 只追加，持鎖驗證完整紀錄；短寫或損壞回報錯誤，不重用已公開的值。
// 程序內保留已驗證的內容（journal 只追加）：每次持鎖時只讀上次之後新增的紀錄，路徑換成別的檔案或長度變短時整份重讀。
// 長時間的 session（例如 Steam）journal 可達數 MB，每次查詢都整份解析會讓系統 handle 清單與 handle 傳輸變慢。
// 物件存續期間持有程序內鎖與 journal 的 flock（巢狀建立時只在最外層加解鎖）。
struct SystemObjectJournal {
    std::recursive_mutex lock;unsigned depth{};
    std::string path;int descriptor{-1};std::uint64_t device{},inode{},end{};std::uint32_t next{0x80000010U};
    std::unordered_map<std::string,std::uint32_t> entries;
    std::uint64_t generation{1}; // 內容整份作廢時遞增；沿用已查得的編號前先核對。
    void forget(){++generation;end=0;next=0x80000010U;entries.clear();}
    void close(){
#if !defined(_WIN32)
        if(descriptor>=0)::close(descriptor);
#endif
        descriptor=-1;device=inode=0;forget();
    }
};
inline SystemObjectJournal& system_object_journal(){static auto& journal=*new SystemObjectJournal;return journal;} // 刻意不解構
class SystemObjectIdentities {
    SystemObjectJournal& journal_;std::uint32_t error_{};bool locked_{};
public:
    explicit SystemObjectIdentities(const std::string& session):journal_(system_object_journal()){
        journal_.lock.lock();
        // 建構不丟出例外：鎖已取得，例外會讓解構函式不執行而留下鎖。
        try{load(session);}catch(...){error_=8;journal_.forget();}
    }
private:
    void load(const std::string& session){
#if !defined(_WIN32)
        auto& j=journal_;const auto path=session+"/system-object-identities";
        if(j.path!=path){if(j.depth){error_=13;return;}j.close();j.path=path;}
        struct stat named{};const bool exists=!::lstat(path.c_str(),&named);
        if(j.descriptor>=0 && !j.depth && (!exists || static_cast<std::uint64_t>(named.st_dev)!=j.device || static_cast<std::uint64_t>(named.st_ino)!=j.inode))j.close();
        if(j.descriptor<0){
            j.descriptor=::open(path.c_str(),O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);
            if(j.descriptor<0){error_=8;return;}
        }
        if(!j.depth){if(!detail::lock_shared_file(j.descriptor,LOCK_EX)){error_=8;return;}}
        ++j.depth;locked_=true;
        struct stat info{};
        if(::fstat(j.descriptor,&info) || !S_ISREG(info.st_mode) || info.st_uid!=::geteuid() || (info.st_mode&077) || info.st_nlink!=1 || info.st_size<0 || info.st_size>64*1024*1024){error_=13;j.forget();return;}
        if(static_cast<std::uint64_t>(info.st_dev)!=j.device || static_cast<std::uint64_t>(info.st_ino)!=j.inode || static_cast<std::uint64_t>(info.st_size)<j.end){
            j.forget();j.device=static_cast<std::uint64_t>(info.st_dev);j.inode=static_cast<std::uint64_t>(info.st_ino);
        }
        const auto size=static_cast<std::uint64_t>(info.st_size);if(size==j.end)return;
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size-j.end));std::size_t done=0;
        while(done<bytes.size()){
            const auto count=::pread(j.descriptor,bytes.data()+done,bytes.size()-done,static_cast<off_t>(j.end+done));
            if(count<0 && errno==EINTR)continue;if(count<=0){error_=13;j.forget();return;}done+=static_cast<std::size_t>(count);
        }
        const auto get=[&](std::size_t at){std::uint32_t value=0;for(unsigned n=0;n<4;++n)value|=std::uint32_t{bytes[at+n]}<<(n*8);return value;};
        for(std::size_t at=0;at<bytes.size();){
            if(bytes.size()-at<8){error_=13;j.forget();return;}
            const auto length=get(at),value=get(at+4);
            if(length<2 || length>65536 || length>bytes.size()-at-8 || value<0x80000010U || (value&15U) || value>0xffffffe0U){error_=13;j.forget();return;}
            std::string key(reinterpret_cast<const char*>(bytes.data()+at+8),length);
            if(!j.entries.emplace(std::move(key),value).second){error_=13;j.forget();return;}
            if(j.next<=value)j.next=value+16;at+=8+length;
        }
        j.end=size;
#else
        (void)session;error_=50;
#endif
    }
public:
    ~SystemObjectIdentities(){
#if !defined(_WIN32)
        if(locked_ && !--journal_.depth && journal_.descriptor>=0)(void)::flock(journal_.descriptor,LOCK_UN);
#endif
        journal_.lock.unlock();
    }
    SystemObjectIdentities(const SystemObjectIdentities&)=delete;
    SystemObjectIdentities& operator=(const SystemObjectIdentities&)=delete;
    std::uint32_t error()const{return error_;}
    std::uint64_t generation()const{return journal_.generation;}
    std::uint32_t find(const std::string& key)const{
        if(error_)return 0;const auto at=journal_.entries.find(key);return at==journal_.entries.end()?0:at->second;
    }
    std::uint32_t resolve(const std::string& key,std::uint32_t alias=0){
        if(error_)return 0;
        if(const auto known=find(key)){if(alias && known!=alias){error_=13;return 0;}return known;}
        if(key.size()<2 || key.size()>65536){error_=13;return 0;}
        auto& j=journal_;
        if(j.next>0xffffffe0U || j.end+8+key.size()>64*1024*1024){error_=8;return 0;}
        const auto value=alias?alias:j.next;
#if !defined(_WIN32)
        std::vector<std::uint8_t> bytes;bytes.reserve(8+key.size());
        for(auto word:{static_cast<std::uint32_t>(key.size()),value})for(unsigned n=0;n<4;++n)bytes.push_back(static_cast<std::uint8_t>(word>>(n*8)));
        bytes.insert(bytes.end(),key.begin(),key.end());std::size_t done=0;
        while(done<bytes.size()){
            const auto count=::pwrite(j.descriptor,bytes.data()+done,bytes.size()-done,static_cast<off_t>(j.end+done));
            if(count<0 && errno==EINTR)continue;if(count<=0){error_=8;j.forget();return 0;}done+=static_cast<std::size_t>(count);
        }
        j.end+=bytes.size();j.entries.emplace(key,value);if(!alias)j.next+=16;return value;
#else
        (void)value;error_=50;return 0;
#endif
    }
};
}
