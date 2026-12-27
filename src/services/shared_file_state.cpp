#include "shared_file_lock.hpp"
#include "shared_file_table.hpp"
#include "x64arm/shared_file_state.hpp"
#include "x64arm/host_services.hpp"
#include "x64arm/process_debugger.hpp"
#include "x64arm/security_access.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <list>
#include <unordered_map>
#include <map>
#include <mutex>
#include <string_view>
#include <vector>
#include <thread>
#include <tuple>
#include <type_traits>
#include <condition_variable>
#if defined(__APPLE__)
#include <fcntl.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
namespace x64arm {
namespace {
// 共用範圍鎖加入程序與 Key；保留同一主檔名，混用舊成品時明確拒絕，不能繞過舊鎖表。
constexpr std::uint64_t magic=UINT64_C(0x3346494c45533458);
struct Owner {std::uint32_t pid{},count{};std::uint64_t birth{};};
struct Open {std::uint64_t object{},birth{};std::uint32_t pid{},count{},access{},sharing{},close_target{},disposition_target{};};
struct Target {std::uint64_t parent_device{},parent_inode{},device{},inode{},created{};std::uint32_t pending{},permanent_pending{},directory{};std::array<char,1024> parent{},leaf{};};
struct Header {std::uint64_t signature{},device{},inode{},created{};std::uint32_t owner_count{},open_count{},target_count{},pending{};std::array<Owner,64> owners{};std::array<Open,4096> opens{};std::array<Target,1024> targets{};};
constexpr std::uint64_t range_magic=UINT64_C(0x32524c4645533458);
struct Range {std::uint64_t object{},offset{},length{},birth{};std::uint32_t pid{},key{},exclusive{},reserved{};};
struct RangeHeader {std::uint64_t signature{},device{},inode{},created{};std::uint32_t count{},reserved{};std::array<Range,4096> locks{};};
constexpr std::size_t range_limit=std::tuple_size_v<decltype(RangeHeader::locks)>;
// 共用表的一格（見 SharedFileTable）：與逐檔紀錄相同的內容放在同一份紀錄。範圍鎖數量放在開頭，沒有人上鎖時不必碰範圍陣列的分頁。
struct Slot {std::uint32_t range_count{},reserved[3]{};Header header{};alignas(16384) std::array<Range,range_limit> ranges{};};
static_assert(sizeof(Slot)%16384==0 && std::is_trivially_copyable_v<Slot>);
#if defined(__APPLE__)
std::uint32_t error(){switch(errno){case ENOENT:return 2;case EACCES:case EPERM:case ELOOP:return 5;case EMFILE:case ENFILE:return 4;case ENOMEM:case ENOSPC:return 8;case EBADF:return 6;case ENAMETOOLONG:return 206;default:return 1117;}}
std::uint32_t category(std::uint32_t access){access=security::mapped_access(access,{0x120089U,0x120116U,0x1200a0U,0x1f01ffU});return ((access&0x21U)?1U:0U)|((access&6U)?2U:0U)|((access&0x10000U)?4U:0U);}
std::uint64_t created(const struct stat& value){return static_cast<std::uint64_t>(value.st_birthtimespec.tv_sec+INT64_C(11644473600))*UINT64_C(10000000)+static_cast<std::uint64_t>(value.st_birthtimespec.tv_nsec)/100;}
// 自身程序的出生識別在程序期間不變；每次開檔都 sysctl 查詢約占開檔成本四成，改為快取（pid 改變時重查）。
std::pair<std::uint32_t,std::uint64_t> identity(){
    static std::mutex mutex;static std::uint32_t cached_pid{};static std::uint64_t cached_birth{};
    const auto pid=static_cast<std::uint32_t>(::getpid());std::lock_guard<std::mutex> lock(mutex);
    if(pid!=cached_pid || !cached_birth){const auto result=process_debugger::query(pid);cached_pid=pid;cached_birth=result.error||result.exited?0:result.identity;}
    return {pid,cached_birth};
}
// 自身程序必然存活：每次加鎖的 reap 都會檢查本程序的紀錄，略過 sysctl。
bool alive(std::uint32_t pid,std::uint64_t birth){if(const auto self=identity();birth && pid==self.first && birth==self.second)return true;const auto result=process_debugger::query(pid);return !result.error && !result.exited && birth && result.identity==birth;}
void update_pending(Header& h){
    h.pending=0;
    for(std::size_t i=0;i<h.target_count;++i)h.targets[i].pending=h.targets[i].permanent_pending;
    for(std::size_t i=0;i<h.open_count;++i){const auto& entry=h.opens[i];if(entry.count && entry.disposition_target)h.targets[entry.disposition_target-1].pending=1;}
    for(std::size_t i=0;i<h.target_count;++i)h.pending|=h.targets[i].pending;
}
void close_object(Header& h,std::uint64_t object,std::uint32_t close_target,std::uint32_t disposition_target){
    if(std::any_of(h.opens.begin(),h.opens.begin()+h.open_count,[&](const auto& entry){return entry.count && entry.object==object;}))return;
    if(close_target)h.targets[close_target-1].permanent_pending=1;
    if(disposition_target)h.targets[disposition_target-1].permanent_pending=1;
}
void reap(Header& h){
    std::map<std::pair<std::uint32_t,std::uint64_t>,bool> processes;
    const auto live=[&](std::uint32_t pid,std::uint64_t birth){const auto key=std::pair{pid,birth};const auto found=processes.find(key);if(found!=processes.end())return found->second;return processes.emplace(key,alive(pid,birth)).first->second;};
    for(std::size_t i=0;i<h.owner_count;++i){auto& owner=h.owners[i];if(owner.count && !live(owner.pid,owner.birth))owner.count=0;}
    for(std::size_t i=0;i<h.open_count;++i){auto& entry=h.opens[i];if(entry.count && !live(entry.pid,entry.birth)){entry.count=0;close_object(h,entry.object,entry.close_target,entry.disposition_target);}}
    update_pending(h);
}
// 紀錄檔已在紀錄鎖內退役（名稱移除）、flock 已釋放、映射已解除時，最後一次 close 只剩釋放資源，
// 但會觸發 APFS 刪除該 inode：系統卷接近滿載時單次數百 µs，FH6 開機每次 CloseHandle 約 250 µs 都在這裡。
// 交給背景執行緒關閉，不占用協調者；建立執行緒或配置失敗時照舊同步關閉。X64ARM_SHARED_FILE_ASYNC_CLOSE=0 關閉。
struct DeferredClose {
    std::mutex mutex;std::condition_variable ready;std::vector<int> descriptors;
    void run(){std::vector<int> batch;for(;;){{std::unique_lock lock(mutex);ready.wait(lock,[&]{return !descriptors.empty();});batch.swap(descriptors);}for(const auto fd:batch)(void)::close(fd);batch.clear();}}
};
DeferredClose* deferred_close(){
    static auto* value=[]() -> DeferredClose* {
        const char* setting=std::getenv("X64ARM_SHARED_FILE_ASYNC_CLOSE");if(setting && std::string_view(setting)=="0")return nullptr;
        try{auto* created=new DeferredClose;std::thread([created]{created->run();}).detach();return created;}catch(...){return nullptr;}  // 程序結束時不解構。
    }();
    return value;
}
void close_record(int fd){
    if(fd<0)return;
    if(auto* closer=deferred_close())try{{std::lock_guard lock(closer->mutex);closer->descriptors.push_back(fd);}closer->ready.notify_one();return;}catch(...){}
    (void)::close(fd);
}
#endif
}
#if defined(__APPLE__)
namespace {
// 其他程序寫入的紀錄內容：索引與名稱都要在範圍內才使用。
bool valid_record(const Header& h){
    if(h.owner_count>h.owners.size() || h.open_count>h.opens.size() || h.target_count>h.targets.size() || h.pending>1)return false;
    for(std::size_t i=0;i<h.open_count;++i)if(h.opens[i].sharing>7 || h.opens[i].close_target>h.target_count || h.opens[i].disposition_target>h.target_count)return false;
    for(std::size_t i=0;i<h.target_count;++i){const auto& t=h.targets[i];if(t.pending>1 || t.permanent_pending>1 || t.directory>1 || t.parent[0]!='/' || !std::memchr(t.parent.data(),0,t.parent.size()) || !std::memchr(t.leaf.data(),0,t.leaf.size()) || !t.leaf[0] || std::strcmp(t.leaf.data(),".")==0 || std::strcmp(t.leaf.data(),"..")==0 || std::strchr(t.leaf.data(),'/'))return false;}
    return true;
}
}
#endif
struct SharedFileState::Storage {
#if defined(__APPLE__)
    int descriptor{-1};Header* data{};std::uint32_t pid{};std::uint64_t birth{};bool registered{};
    // retained：已取消登錄、留在程序內快取的紀錄；淘汰時仍要依最後參與者規則收尾。
    bool retained{};std::string key,record_name,session;
    int range_directory{-1},range_descriptor{-1};RangeHeader* ranges{};
    // 範圍鎖：逐檔紀錄指向 ranges，共用表指向格位內的欄位。
    std::uint32_t* range_count{};Range* range_locks{};
    // 共用表模式：table 非空時不使用上面的描述元，紀錄鎖改用格位鎖。
    std::shared_ptr<detail::SharedFileTable> table;std::uint32_t slot{detail::SharedFileTable::none};detail::SharedFileTable::Key slot_key;Slot* slot_data{};
    // 已建立內容、尚未登錄：開啟失敗時仍要依最後參與者規則收尾。
    bool prepared{};
    bool lock_record(){return table?table->lock(slot):detail::lock_shared_file(descriptor,LOCK_EX);}
    void unlock_record(){if(table)table->unlock(slot);else (void)::flock(descriptor,LOCK_UN);}
    std::mutex mutex;std::map<std::uint32_t,int> directories;
    struct Guard {Storage& storage;std::unique_lock<std::mutex> lock;Guard(Storage& s):storage(s),lock(s.mutex){if(!s.lock_record())throw HostCallFault("無法鎖定共用檔案狀態");}~Guard(){storage.unlock_record();}};
    std::uint32_t open_ranges(){
        if(range_count)return 0;
        const auto name="file-ranges-v2-"+std::to_string(data->device)+"-"+std::to_string(data->inode)+"-"+std::to_string(data->created);
        bool fresh=false;
        range_descriptor=::openat(range_directory,name.c_str(),O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);fresh=range_descriptor>=0;
        if(!fresh && errno==EEXIST)range_descriptor=::openat(range_directory,name.c_str(),O_RDWR|O_CLOEXEC|O_NOFOLLOW);
        if(range_descriptor<0)return error();
        struct FreshRange {Storage& storage;const std::string& name;bool fresh,keep{};~FreshRange(){if(keep || !fresh)return;struct stat opened{},entry{};if(!::fstat(storage.range_descriptor,&opened) && !::fstatat(storage.range_directory,name.c_str(),&entry,AT_SYMLINK_NOFOLLOW) && opened.st_dev==entry.st_dev && opened.st_ino==entry.st_ino)(void)::unlinkat(storage.range_directory,name.c_str(),0);}} cleanup{*this,name,fresh};
        struct stat record{};if(::fstat(range_descriptor,&record) || !S_ISREG(record.st_mode) || record.st_nlink!=1 || record.st_uid!=::geteuid() || (record.st_mode&077))return 5;
        if(fresh && ::ftruncate(range_descriptor,sizeof(RangeHeader)))return error();
        if(!fresh && record.st_size!=sizeof(RangeHeader))return 6;
        const auto mapped=::mmap(nullptr,sizeof(RangeHeader),PROT_READ|PROT_WRITE,MAP_SHARED,range_descriptor,0);if(mapped==MAP_FAILED)return 8;
        ranges=static_cast<RangeHeader*>(mapped);
        if(fresh){ranges->signature=range_magic;ranges->device=data->device;ranges->inode=data->inode;ranges->created=data->created;}
        if(ranges->signature!=range_magic || ranges->device!=data->device || ranges->inode!=data->inode || ranges->created!=data->created || ranges->count>ranges->locks.size() || ranges->reserved)return 6;
        for(std::size_t i=0;i<ranges->count;++i){const auto& r=ranges->locks[i];if(!r.object || !r.length || !r.pid || !r.birth || r.offset>INT64_MAX || r.length>UINT64_MAX-r.offset || r.exclusive>1 || r.reserved)return 6;}
        range_count=&ranges->count;range_locks=ranges->locks.data();cleanup.keep=true;return 0;
    }
    void clean_ranges(){
        if(!range_count)return;auto count=std::atomic_ref(*range_count).load(std::memory_order_relaxed);
        for(std::uint32_t i=0;i<count;){const auto& held=range_locks[i];
            if(std::any_of(data->opens.begin(),data->opens.begin()+data->open_count,[&](const auto& entry){return entry.count && entry.object==held.object && entry.pid==held.pid && entry.birth==held.birth;})){++i;continue;}
            range_locks[i]=range_locks[--count];range_locks[count]={};
        }
        std::atomic_ref(*range_count).store(count,std::memory_order_release);
    }
    void refresh(){for(std::uint32_t i=0;i<data->target_count;++i){
        const auto& target=data->targets[i];struct stat parent{};
        // 另一程序可在同一 target index 上改名；不能繼續使用舊目錄描述元。
        if(const auto found=directories.find(i);found!=directories.end()){
            if(!::fstat(found->second,&parent) && target.parent_device==static_cast<std::uint64_t>(parent.st_dev) && target.parent_inode==parent.st_ino)continue;
            ::close(found->second);directories.erase(found);
        }
        const auto fd=::open(target.parent.data(),O_SEARCH|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
        if(fd>=0 && !::fstat(fd,&parent) && target.parent_device==static_cast<std::uint64_t>(parent.st_dev) && target.parent_inode==parent.st_ino){
            try{directories.emplace(i,fd);}catch(...){::close(fd);throw;}
        }else if(fd>=0)::close(fd);
    }}
    void cleanup(){
        auto& h=*data;if(!h.pending || std::any_of(h.owners.begin(),h.owners.begin()+h.owner_count,[](const auto& v){return v.count;}) || std::any_of(h.opens.begin(),h.opens.begin()+h.open_count,[](const auto& v){return v.count;}))return;
        refresh();for(std::uint32_t i=0;i<h.target_count;++i){auto& target=h.targets[i];const auto found=directories.find(i);if(!target.pending || found==directories.end())continue;struct stat file{};
            const detail::DirectoryNameLock names(session,found->second);
            const auto queried=::fstatat(found->second,target.leaf.data(),&file,AT_SYMLINK_NOFOLLOW);
            const bool replaced=!queried && (target.device!=static_cast<std::uint64_t>(file.st_dev) || target.inode!=file.st_ino || target.created!=created(file));
            const bool removed=queried?(errno==ENOENT):replaced || !::unlinkat(found->second,target.leaf.data(),target.directory?AT_REMOVEDIR:0);
            // 刪除完成的是這個名稱；清除已完成的 pending，其他硬連結仍可重新開啟或刪除。
            // 真正的權限／I/O 失敗保留 pending，不把未完成的刪除宣稱為成功。
            if(removed)target.pending=target.permanent_pending=0;
        }
        update_pending(h);
    }
    // 只清除用過的項目：各陣列在數量以外恆為 0，整格清零會碰到約 2.5 MB 的分頁。
    static void clear(Slot& value){
        auto& h=value.header;h.signature=0;
        std::fill_n(h.owners.begin(),std::min<std::size_t>(h.owner_count,h.owners.size()),Owner{});
        std::fill_n(h.opens.begin(),std::min<std::size_t>(h.open_count,h.opens.size()),Open{});
        for(std::size_t i=0;i<std::min<std::size_t>(h.target_count,h.targets.size());++i)std::memset(&h.targets[i],0,sizeof(Target));
        std::fill_n(value.ranges.begin(),std::min<std::size_t>(value.range_count,value.ranges.size()),Range{});
        value.range_count=0;h.device=h.inode=h.created=0;h.owner_count=h.open_count=h.target_count=h.pending=0;
    }
    void clear(){clear(*slot_data);}
    // 呼叫者持有紀錄鎖。最後一個參與者離開、沒有開啟／待刪除／範圍鎖時移除兩份紀錄，
    // 避免長駐命名空間每開過一個檔案就累積約 2.5 MB。open() 的鎖順序是 directory → 紀錄，
    // 這裡反向只能用非阻塞 directory 鎖；正在載入的程序持有 directory 鎖時保留紀錄給它沿用。
    void retire(){
        auto& h=*data;
        if(h.pending || std::any_of(h.owners.begin(),h.owners.begin()+h.owner_count,[](const auto& v){return v.count;}) || std::any_of(h.opens.begin(),h.opens.begin()+h.open_count,[](const auto& v){return v.count;}))return;
        if(range_count){clean_ranges();if(std::atomic_ref(*range_count).load(std::memory_order_acquire))return;}
        if(table){(void)table->retire(slot,slot_key,[&]{clear();});return;}
        const auto suffix=std::to_string(h.device)+"-"+std::to_string(h.inode);
        const auto range_name="file-ranges-v2-"+suffix+"-"+std::to_string(h.created),lifetime_name="file-lifetime-"+suffix;
        if(range_directory<0 || ::flock(range_directory,LOCK_EX|LOCK_NB))return;
        // 只刪除仍指向本紀錄 inode 的名稱，不碰已被重建或替換的同名紀錄。
        const auto remove=[&](int fd,const std::string& name){struct stat opened{},entry{};
            if(fd>=0 && !::fstat(fd,&opened) && !::fstatat(range_directory,name.c_str(),&entry,AT_SYMLINK_NOFOLLOW) && opened.st_dev==entry.st_dev && opened.st_ino==entry.st_ino)(void)::unlinkat(range_directory,name.c_str(),0);};
        remove(range_descriptor,range_name);remove(descriptor,lifetime_name);
        (void)::flock(range_directory,LOCK_UN);
    }
    // 呼叫者持有紀錄鎖：以本程序身分登錄參與者。
    std::uint32_t register_owner(){
        auto& h=*data;Owner* owner=nullptr;for(std::size_t i=0;i<h.owner_count;++i)if(h.owners[i].pid==pid && h.owners[i].birth==birth){owner=&h.owners[i];break;}
        if(!owner)for(std::size_t i=0;i<h.owner_count;++i)if(!h.owners[i].count){owner=&h.owners[i];break;}
        if(!owner){if(h.owner_count==h.owners.size())return 8;owner=&h.owners[h.owner_count++];}
        if(owner->count==UINT32_MAX)return 8;*owner={pid,owner->count+1,birth};registered=true;return 0;
    }
    void unregister_owner(){
        for(std::size_t i=0;i<data->owner_count;++i){auto& owner=data->owners[i];if(owner.pid==pid && owner.birth==birth && owner.count){--owner.count;break;}}
        registered=false;
    }
    // 名稱仍指向本描述元的 inode（未被其他程序退役或替換）。
    bool linked(int fd,const std::string& entry_name){
        struct stat opened{},entry{};
        return fd>=0 && !::fstat(fd,&opened) && !::fstatat(range_directory,entry_name.c_str(),&entry,AT_SYMLINK_NOFOLLOW) && opened.st_dev==entry.st_dev && opened.st_ino==entry.st_ino;
    }
    // 最後一個 SharedFileState 釋放時：照常取消登錄並執行待刪除；沒有待刪除時保留描述元與映射供重開，
    // 不退役紀錄名稱。回傳 false 表示已依原規則退役，由解構關閉。
    bool release_for_retain(){
        Guard guard(*this);reap(*data);unregister_owner();cleanup();
        if(data->pending){retire();return false;}
        retained=true;return true;
    }
    // 從快取重新登錄：名稱與檔案身分都要一致，否則交回完整開啟流程（淘汰時依規則退役）。
    bool reuse(const FileMetadata& info){
        Guard guard(*this);auto& h=*data;
        if(h.signature!=magic || h.device!=info.device || h.inode!=info.id || h.created!=info.created || !range_count)return false;
        if(table){
            // 保留期間格位可能已退役並配置給別的檔案；身分以索引項目為準。
            if(!table->matches(slot,slot_key))return false;
            reap(h);if(register_owner())return false;
            retained=false;refresh();clean_ranges();return true;
        }
        const auto range_name="file-ranges-v2-"+std::to_string(h.device)+"-"+std::to_string(h.inode)+"-"+std::to_string(h.created);
        if(!linked(descriptor,record_name) || !linked(range_descriptor,range_name))return false;
        reap(h);if(register_owner())return false;
        retained=false;refresh();clean_ranges();return true;
    }
    ~Storage(){
        if((registered || retained || prepared) && data)try{
            Guard guard(*this);
            // 保留中的格位已被其他程序退役（可能已屬於別的檔案）時，沒有東西要收尾。
            if(!table || (table->matches(slot,slot_key) && data->signature==magic)){reap(*data);if(registered)unregister_owner();retained=false;cleanup();retire();}
        }catch(...){}
        for(const auto& [index,fd]:directories){(void)index;::close(fd);}if(slot_data){::munmap(slot_data,sizeof(Slot));return;}if(ranges)::munmap(ranges,sizeof(RangeHeader));close_record(range_descriptor);if(range_directory>=0)::close(range_directory);if(data)::munmap(data,sizeof(Header));close_record(descriptor);
    }
#endif
};
#if defined(__APPLE__)
namespace {
// 程序內保留最近關閉的共用檔案紀錄。素材載入反覆「開檔→讀→關檔」，每次都重建約 2.7 MB 的紀錄
//（openat／ftruncate／mmap，關檔再 munmap／unlink，約 15 個系統呼叫、數百 µs）。保留期間不登錄為參與者，
// 其他程序的共用模式、待刪除與退役規則都不受影響；重開時核對名稱仍指向同一 inode 再重新登錄。
// X64ARM_SHARED_FILE_RETAIN=0 關閉。
bool retain_enabled(){
    static const bool enabled=[]{const char* value=std::getenv("X64ARM_SHARED_FILE_RETAIN");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// 容量：大型遊戲開機逐一開啟上千個資產檔並反覆重開（FH6 開機約 6600 次 CreateFileW），64 筆時幾乎每次都淘汰重建
//（706 個檔案的目錄重開與首次開檔同樣約 300 µs，保留命中時約 100 µs）。每筆約占 3～4 個描述元與兩段共享映射
//（稀疏檔只寫入標頭頁），1024 筆約 4 千個描述元。以雜湊索引取用，避免線性搜尋。X64ARM_SHARED_FILE_RETAIN_CAPACITY 覆寫。
std::size_t retained_capacity(){
    static const std::size_t value=[]{const char* text=std::getenv("X64ARM_SHARED_FILE_RETAIN_CAPACITY");
        if(!text || !*text)return std::size_t{1024};const auto parsed=std::strtoull(text,nullptr,10);return static_cast<std::size_t>(std::clamp<unsigned long long>(parsed,1,65536));}();
    return value;
}
// Storage 是私有型別：快取以型別抹除保存，刪除器由成員函式提供（解構即依最後參與者規則收尾）。
using RetainedStorage=std::unique_ptr<void,void(*)(void*)>;
using RetainedList=std::list<std::pair<std::string,RetainedStorage>>;
struct Retained {std::mutex mutex;RetainedList items;std::unordered_map<std::string,RetainedList::iterator> index;};
Retained& retained(){
    // 程序結束時清空：依規則退役保留的紀錄，不在共用命名空間留下沒有參與者的檔案。
    static auto* value=[]{auto* created=new Retained;std::atexit([]{RetainedList items;
        {std::lock_guard lock(retained().mutex);items.swap(retained().items);retained().index.clear();}});return created;}();
    return *value;
}
RetainedStorage retained_take(const std::string& key){
    auto& cache=retained();std::lock_guard lock(cache.mutex);
    const auto found=cache.index.find(key);if(found==cache.index.end())return RetainedStorage{nullptr,nullptr};
    auto storage=std::move(found->second->second);cache.items.erase(found->second);cache.index.erase(found);return storage;
}
}  // namespace
#endif
SharedFileState::SharedFileState(std::unique_ptr<Storage> storage):storage_(std::move(storage)){}
SharedFileState::~SharedFileState(){
#if defined(__APPLE__)
    if(!storage_ || !storage_->registered || !storage_->data || storage_->key.empty() || !retain_enabled())return;
    try{
        if(!storage_->release_for_retain())return;
        auto key=storage_->key;RetainedStorage entry{storage_.release(),[](void* value){delete static_cast<Storage*>(value);}};
        // 淘汰項：同鍵的舊保留項（另一個 SharedFileState 先釋放）與超過容量的最舊項，都在快取鎖外收尾。
        RetainedStorage replaced{nullptr,nullptr},evicted{nullptr,nullptr};
        {
            auto& cache=retained();std::lock_guard lock(cache.mutex);
            if(const auto previous=cache.index.find(key);previous!=cache.index.end()){replaced=std::move(previous->second->second);cache.items.erase(previous->second);cache.index.erase(previous);}
            cache.items.emplace_front(key,std::move(entry));cache.index[std::move(key)]=cache.items.begin();
            if(cache.items.size()>retained_capacity()){evicted=std::move(cache.items.back().second);cache.index.erase(cache.items.back().first);cache.items.pop_back();}
        }
        // 淘汰的紀錄在快取鎖外收尾（取紀錄鎖、依規則退役）。
    }catch(...){}
#endif
}
std::pair<std::shared_ptr<SharedFileState>,std::uint32_t> SharedFileState::open(const std::string& session,const FileMetadata& info,bool create,bool volume_device){
#if !defined(__APPLE__)
    (void)session;(void)info;(void)create;(void)volume_device;return {{},50};
#else
    if(session.empty())return {{},0};
    const auto name=std::string(volume_device?"volume-lifetime-":"file-lifetime-")+std::to_string(info.device)+"-"+std::to_string(info.id);
    const auto key=session+"/"+name;
    if(retain_enabled())if(auto erased=retained_take(key)){
        std::unique_ptr<Storage> cached(static_cast<Storage*>(erased.release()));
        if(cached->reuse(info))return {std::shared_ptr<SharedFileState>(new SharedFileState(std::move(cached))),0};
        cached.reset();  // 名稱已退役或檔案已替換：依最後參與者規則收尾後走完整開啟。
    }
    if(auto table=detail::SharedFileTable::attach(session,sizeof(Slot)))return open_slot(std::move(table),key,info,create,volume_device);
    auto storage=std::make_unique<Storage>();storage->key=key;storage->record_name=name;storage->session=session;
    struct Fd {int value;~Fd(){if(value>=0)::close(value);}} directory{::open(session.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW)};struct stat root{};
    if(directory.value<0 || ::fstat(directory.value,&root) || root.st_uid!=::geteuid() || (root.st_mode&077))return {{},5};
    // 同一命名空間的建立／載入序列化，接收端不會讀到半初始化的 record。
    struct DirectoryGuard {int fd;explicit DirectoryGuard(int value):fd(value){if(!detail::lock_shared_file(fd,LOCK_EX))throw HostCallFault("無法鎖定檔案共享命名空間");}~DirectoryGuard(){(void)::flock(fd,LOCK_UN);}} directory_guard(directory.value);
    bool fresh=false;
    struct FreshCleanup {int directory;const std::string& name;const std::unique_ptr<Storage>& storage;const bool& fresh;bool keep{};~FreshCleanup(){if(keep || !fresh || !storage)return;struct stat opened{},entry{};if(!::fstat(storage->descriptor,&opened) && !::fstatat(directory,name.c_str(),&entry,AT_SYMLINK_NOFOLLOW) && opened.st_dev==entry.st_dev && opened.st_ino==entry.st_ino)(void)::unlinkat(directory,name.c_str(),0);}} fresh_cleanup{directory.value,name,storage,fresh};
    if(create){storage->descriptor=::openat(directory.value,name.c_str(),O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);fresh=storage->descriptor>=0;if(!fresh && errno!=EEXIST)return {{},error()};}
    if(storage->descriptor<0)storage->descriptor=::openat(directory.value,name.c_str(),O_RDWR|O_CLOEXEC|O_NOFOLLOW);
    if(storage->descriptor<0)return !create && errno==ENOENT?std::pair<std::shared_ptr<SharedFileState>,std::uint32_t>{{},0}:std::pair<std::shared_ptr<SharedFileState>,std::uint32_t>{{},error()};
    const auto [pid,birth]=identity();if(!birth)return {{},50};storage->pid=pid;storage->birth=birth;
    Storage::Guard guard(*storage);struct stat record{};
    storage->range_directory=::fcntl(directory.value,F_DUPFD_CLOEXEC,0);if(storage->range_directory<0)return {{},error()};
    if(::fstat(storage->descriptor,&record) || !S_ISREG(record.st_mode) || record.st_uid!=::geteuid() || (record.st_mode&077))return {{},5};
    if(fresh && ::ftruncate(storage->descriptor,sizeof(Header)))return {{},error()};
    if(!fresh && record.st_size!=sizeof(Header))return {{},6};const auto mapped=::mmap(nullptr,sizeof(Header),PROT_READ|PROT_WRITE,MAP_SHARED,storage->descriptor,0);if(mapped==MAP_FAILED)return {{},8};storage->data=static_cast<Header*>(mapped);auto& h=*storage->data;
    if(!fresh && (h.signature!=magic || h.device!=info.device || h.inode!=info.id || h.owner_count>h.owners.size() || h.open_count>h.opens.size() || h.target_count>h.targets.size() || h.pending>1))return {{},6};
    if(!fresh && !valid_record(h))return {{},6};
    if(!fresh){reap(h);storage->cleanup();}
    if(fresh || h.created!=info.created){if(!fresh && (std::any_of(h.owners.begin(),h.owners.begin()+h.owner_count,[](const auto& v){return v.count;}) || std::any_of(h.opens.begin(),h.opens.begin()+h.open_count,[](const auto& v){return v.count;})))return {{},6};if(!fresh)std::memset(mapped,0,sizeof(Header));h.signature=magic;h.device=info.device;h.inode=info.id;h.created=info.created;}
    if(const auto code=storage->register_owner())return {{},code};storage->refresh();
    if(const auto code=storage->open_ranges())return {{},code};storage->clean_ranges();
    fresh_cleanup.keep=true;return {std::shared_ptr<SharedFileState>(new SharedFileState(std::move(storage))),0};
#endif
}
#if defined(__APPLE__)
// 表已滿：逐格回收沒有存活參與者的紀錄（程序異常結束時留下）。只在配置失敗時執行。
void SharedFileState::sweep(const std::shared_ptr<detail::SharedFileTable>& table){
    const auto used=table->used();
    for(std::uint32_t slot=0;slot<used;++slot){
        if(!table->try_lock(slot))continue;
        const auto key=table->key(slot);
        struct Unlock{detail::SharedFileTable& table;std::uint32_t slot;~Unlock(){table.unlock(slot);}} unlock{*table,slot};
        if(!key.kind)continue;
        Storage storage;storage.session=table->session();storage.table=table;storage.slot=slot;storage.slot_key=key;
        if(!(storage.slot_data=static_cast<Slot*>(table->map(slot))))return;
        storage.data=&storage.slot_data->header;storage.range_count=&storage.slot_data->range_count;storage.range_locks=storage.slot_data->ranges.data();
        if(storage.data->signature==magic && valid_record(*storage.data) && *storage.range_count<=range_limit){reap(*storage.data);storage.cleanup();storage.retire();}
    }
}
std::pair<std::shared_ptr<SharedFileState>,std::uint32_t> SharedFileState::open_slot(std::shared_ptr<detail::SharedFileTable> table,const std::string& key,const FileMetadata& info,bool create,bool volume_device){
    const auto [pid,birth]=identity();if(!birth)return {{},50};
    const detail::SharedFileTable::Key slot_key{info.device,info.id,volume_device?2U:1U};
    bool swept=false;
    for(;;){
        bool full=false;const auto slot=table->find(slot_key,create,full);
        if(slot==detail::SharedFileTable::none){
            if(!full)return {{},0};
            if(swept)return {{},8};
            swept=true;sweep(table);continue;
        }
        auto storage=std::make_unique<Storage>();storage->key=key;storage->session=table->session();storage->table=table;storage->slot=slot;storage->slot_key=slot_key;storage->pid=pid;storage->birth=birth;
        if(!(storage->slot_data=static_cast<Slot*>(table->map(slot))))return {{},8};
        storage->data=&storage->slot_data->header;storage->range_count=&storage->slot_data->range_count;storage->range_locks=storage->slot_data->ranges.data();
        std::uint32_t code=0;
        {
            Storage::Guard guard(*storage);
            if(!table->matches(slot,slot_key))continue;  // 取得格位鎖之前已被退役。
            auto& h=*storage->data;const bool fresh=!h.signature;
            if(fresh && !create)return {{},0};
            if(!fresh){
                if(h.signature!=magic || h.device!=info.device || h.inode!=info.id || !valid_record(h) || *storage->range_count>range_limit)return {{},6};
                for(std::size_t i=0;i<*storage->range_count;++i){const auto& r=storage->range_locks[i];if(!r.object || !r.length || !r.pid || !r.birth || r.offset>INT64_MAX || r.length>UINT64_MAX-r.offset || r.exclusive>1 || r.reserved)return {{},6};}
                reap(h);storage->cleanup();
                if(h.created!=info.created){  // inode 已由另一個檔案重用。
                    if(std::any_of(h.owners.begin(),h.owners.begin()+h.owner_count,[](const auto& v){return v.count;}) || std::any_of(h.opens.begin(),h.opens.begin()+h.open_count,[](const auto& v){return v.count;}))return {{},6};
                    storage->clear();
                }
            }
            if(!h.signature){h.device=info.device;h.inode=info.id;h.created=info.created;h.signature=magic;}
            storage->prepared=true;
            code=storage->register_owner();
            if(!code){storage->prepared=false;storage->refresh();storage->clean_ranges();}
        }
        if(code)return {{},code};
        return {std::shared_ptr<SharedFileState>(new SharedFileState(std::move(storage))),0};
    }
}
#endif
std::uint32_t SharedFileState::sharing(std::uint32_t access,std::uint32_t sharing,std::uint64_t ignore,bool allow_pending){
#if !defined(__APPLE__)
    (void)access;(void)sharing;(void)ignore;(void)allow_pending;return 50;
#else
    Storage::Guard guard(*storage_);auto& h=*storage_->data;reap(h);if(h.pending && !allow_pending)return 5;
    for(std::size_t i=0;i<h.open_count;++i){const auto& v=h.opens[i];if(v.count && v.object!=ignore && ((category(access)&~v.sharing) || (category(v.access)&~sharing)))return 32;}return 0;
#endif
}
bool SharedFileState::pending(){
#if !defined(__APPLE__)
    return false;
#else
    Storage::Guard guard(*storage_);reap(*storage_->data);return storage_->data->pending;
#endif
}
std::pair<std::shared_ptr<SharedFileLease>,std::uint32_t> SharedFileState::acquire(std::uint64_t object,std::uint32_t access,std::uint32_t sharing,bool existing,std::uint32_t close_target){
#if !defined(__APPLE__)
    (void)object;(void)access;(void)sharing;(void)existing;(void)close_target;return {{},50};
#else
    if(sharing>7)return {{},87};Storage::Guard guard(*storage_);auto& h=*storage_->data;reap(h);if(close_target>h.target_count)return {{},6};
    std::uint32_t disposition_target{};const Open* original=nullptr;if(object)for(std::size_t i=0;i<h.open_count;++i)if(h.opens[i].count && h.opens[i].object==object){original=&h.opens[i];break;}
    if(object && !original)return {{},6};
    if(original){access=original->access;sharing=original->sharing;close_target=original->close_target;disposition_target=original->disposition_target;}
    else if(!existing){if(h.pending)return {{},5};for(std::size_t i=0;i<h.open_count;++i){const auto& v=h.opens[i];if(v.count && ((category(access)&~v.sharing) || (category(v.access)&~sharing)))return {{},32};}}
    static std::atomic<std::uint32_t> sequence{1};if(!object)do{object=(static_cast<std::uint64_t>(storage_->pid)<<32)|sequence.fetch_add(1);}while(std::any_of(h.opens.begin(),h.opens.begin()+h.open_count,[&](const auto& v){return v.count && v.object==object;}));
    Open* slot=nullptr;for(std::size_t i=0;i<h.open_count;++i)if(h.opens[i].count && h.opens[i].object==object && h.opens[i].pid==storage_->pid && h.opens[i].birth==storage_->birth){slot=&h.opens[i];break;}
    if(!slot)for(std::size_t i=0;i<h.open_count;++i)if(!h.opens[i].count){slot=&h.opens[i];break;}
    if(!slot){if(h.open_count==h.opens.size())return {{},8};slot=&h.opens[h.open_count++];}
    const auto count=slot->count;if(count==UINT32_MAX)return {{},8};auto lease=std::shared_ptr<SharedFileLease>(new SharedFileLease(shared_from_this(),object));*slot={object,storage_->birth,storage_->pid,count+1,access,sharing,close_target,disposition_target};return {std::move(lease),0};
#endif
}
void SharedFileState::release(std::uint64_t object){
#if defined(__APPLE__)
    Storage::Guard guard(*storage_);auto& h=*storage_->data;reap(h);for(std::size_t i=0;i<h.open_count;++i){auto& v=h.opens[i];if(v.count && v.object==object && v.pid==storage_->pid && v.birth==storage_->birth){--v.count;close_object(h,object,v.close_target,v.disposition_target);update_pending(h);break;}}
    storage_->clean_ranges();
#else
    (void)object;
#endif
}
std::uint32_t SharedFileState::range_conflict(std::uint64_t object,std::uint64_t offset,std::uint64_t length,bool writing,std::uint32_t key){
#if !defined(__APPLE__)
    (void)object;(void)offset;(void)length;(void)writing;(void)key;return 50;
#else
    if(!length || !std::atomic_ref(*storage_->range_count).load(std::memory_order_acquire))return 0;
    Storage::Guard guard(*storage_);
    const auto conflict=[&](){for(std::size_t i=0;i<*storage_->range_count;++i){const auto& r=storage_->range_locks[i];
        const bool own=r.object==object && r.pid==storage_->pid && r.birth==storage_->birth && r.key==key;
        if(offset<r.offset+r.length && r.offset<offset+length && (own?writing && !r.exclusive:writing || r.exclusive))return true;
    }return false;};
    if(!conflict())return 0;reap(*storage_->data);storage_->clean_ranges();return conflict()?33U:0U;
#endif
}
std::uint32_t SharedFileState::mutate_size(const std::function<std::uint32_t()>& operation){
#if defined(__APPLE__)
    Storage::Guard guard(*storage_);
#endif
    return operation();
}
std::uint32_t SharedFileState::range_lock(std::uint64_t object,std::uint64_t offset,std::uint64_t length,bool exclusive,bool unlock,const std::function<std::uint32_t()>& native,bool adopt,std::uint32_t key){
#if !defined(__APPLE__)
    (void)object;(void)offset;(void)length;(void)exclusive;(void)unlock;(void)native;(void)adopt;(void)key;return 50;
#else
    if(!object || !length || offset>INT64_MAX || length>UINT64_MAX-offset)return 87;
    Storage::Guard guard(*storage_);reap(*storage_->data);storage_->clean_ranges();auto& count=*storage_->range_count;auto* const locks=storage_->range_locks;
    const auto own=[&](const Range& r){return r.object==object && r.pid==storage_->pid && r.birth==storage_->birth && r.key==key;};
    if(!unlock){
        for(std::size_t i=0;i<count;++i){const auto& r=locks[i];
            if(adopt && own(r) && r.offset==offset && r.length==length && r.exclusive==static_cast<unsigned>(exclusive))return 0;
            if(offset<r.offset+r.length && r.offset<offset+length && (exclusive || (r.exclusive && !own(r))))return 33;
        }
        if(count==range_limit)return 8;if(const auto code=native())return code;
        locks[count]={object,offset,length,storage_->birth,storage_->pid,key,exclusive?1U:0U,0};std::atomic_ref(count).store(count+1,std::memory_order_release);return 0;
    }
    std::size_t index=count;for(std::size_t i=0;i<count;++i)if(own(locks[i]) && locks[i].offset==offset && locks[i].length==length){index=i;if(locks[i].exclusive)break;}
    if(index==count)return 158;if(const auto code=native())return code;const auto last=count-1;
    locks[index]=locks[last];locks[last]={};std::atomic_ref(count).store(last,std::memory_order_release);return 0;
#endif
}
SharedFileLease::~SharedFileLease(){try{state_->release(identity_);}catch(...) {}}
std::pair<std::uint32_t,std::uint32_t> SharedFileState::target(int descriptor,std::string_view leaf,const FileMetadata& info,bool directory){
#if !defined(__APPLE__)
    (void)descriptor;(void)leaf;(void)info;(void)directory;return {0,50};
#else
    if(leaf.empty() || leaf=="." || leaf==".." || leaf.find('/')!=leaf.npos || leaf.find('\0')!=leaf.npos || leaf.size()>=Target{}.leaf.size())return {0,87};std::array<char,1024> path{};struct stat parent{},file{};
    if(::fstat(descriptor,&parent) || !S_ISDIR(parent.st_mode) || ::fcntl(descriptor,F_GETPATH,path.data()))return {0,error()};
    (void)file;Storage::Guard guard(*storage_);auto& h=*storage_->data;if(info.device!=h.device || info.id!=h.inode || info.created!=h.created)return {0,6};std::uint32_t index=h.target_count;
    for(std::uint32_t i=0;i<h.target_count;++i){const auto& t=h.targets[i];if(t.parent_device==static_cast<std::uint64_t>(parent.st_dev) && t.parent_inode==parent.st_ino && std::string_view(t.leaf.data())==leaf){index=i;break;}}
    if(index==h.targets.size())return {0,8};const auto copy=::fcntl(descriptor,F_DUPFD_CLOEXEC,3);if(copy<0)return {0,error()};
    auto& t=h.targets[index];t.parent_device=static_cast<std::uint64_t>(parent.st_dev);t.parent_inode=parent.st_ino;t.device=info.device;t.inode=info.id;t.created=info.created;t.directory=directory;std::copy(path.begin(),path.end(),t.parent.begin());t.leaf.fill(0);std::copy(leaf.begin(),leaf.end(),t.leaf.begin());
    if(index==h.target_count)++h.target_count;const auto old=storage_->directories.find(index);if(old!=storage_->directories.end()){::close(old->second);old->second=copy;}else storage_->directories.emplace(index,copy);return {index+1,0};
#endif
}
std::uint32_t SharedFileState::relocate_targets(int source,std::string_view from,int destination,std::string_view to,const FileMetadata& info,const std::function<std::uint32_t()>& operation){
#if !defined(__APPLE__)
    (void)source;(void)from;(void)destination;(void)to;(void)info;return operation();
#else
    Storage::Guard guard(*storage_);auto& h=*storage_->data;
    if(info.device!=h.device || info.id!=h.inode || info.created!=h.created)return 6;
    struct stat parent{},next_parent{};if(::fstat(source,&parent))return error();
    bool matched=false;
    const auto matches=[&](const Target& target){return target.parent_device==static_cast<std::uint64_t>(parent.st_dev) && target.parent_inode==parent.st_ino && std::string_view(target.leaf.data())==from;};
    for(std::uint32_t i=0;i<h.target_count;++i)matched|=matches(h.targets[i]);
    if(!matched)return operation();
    if(to.empty() || to=="." || to==".." || to.find('/')!=to.npos || to.find('\0')!=to.npos || to.size()>=Target{}.leaf.size())return 87;
    std::array<char,1024> path{};
    if(::fstat(destination,&next_parent) || !S_ISDIR(next_parent.st_mode) || ::fcntl(destination,F_GETPATH,path.data()))return error();
    // 在更動檔案前完成所有配置。沿用原 target index，其他程序的 close／
    // disposition 引用與 pending 旗標不變，亦不因反覆改名增加紀錄。
    struct Prepared {std::map<std::uint32_t,int> values;~Prepared(){for(const auto& [index,fd]:values){(void)index;::close(fd);}}} prepared;
    for(std::uint32_t i=0;i<h.target_count;++i)if(matches(h.targets[i])){
        const auto fd=::fcntl(destination,F_DUPFD_CLOEXEC,3);if(fd<0)return error();
        try{prepared.values.emplace(i,fd);}catch(...){::close(fd);throw;}
    }
    if(const auto code=operation())return code;
    for(const auto& [index,fd]:prepared.values){
        (void)fd;auto& target=h.targets[index];target.parent_device=static_cast<std::uint64_t>(next_parent.st_dev);target.parent_inode=next_parent.st_ino;
        target.parent=path;target.leaf.fill(0);std::copy(to.begin(),to.end(),target.leaf.begin());
        if(const auto old=storage_->directories.find(index);old!=storage_->directories.end()){::close(old->second);storage_->directories.erase(old);}
    }
    storage_->directories.merge(prepared.values);return 0;
#endif
}
std::uint32_t SharedFileState::disposition(std::uint32_t index,bool pending,std::uint64_t object){
#if !defined(__APPLE__)
    (void)index;(void)pending;(void)object;return 50;
#else
    Storage::Guard guard(*storage_);auto& h=*storage_->data;reap(h);
    if(index>h.target_count || (pending && !index))return 6;
    if(object){
        bool found=false;
        for(std::size_t i=0;i<h.open_count;++i){auto& entry=h.opens[i];if(entry.count && entry.object==object){entry.disposition_target=pending?index:0;found=true;}}
        if(!found)return 6;
    }else{if(!index)return 6;h.targets[index-1].permanent_pending=pending;}
    update_pending(h);return 0;
#endif
}
std::uint32_t SharedFileState::close_target(std::uint64_t object,std::uint32_t target){
#if !defined(__APPLE__)
    (void)object;(void)target;return 50;
#else
    Storage::Guard guard(*storage_);auto& h=*storage_->data;if(target>h.target_count)return 6;bool found=false;for(std::size_t i=0;i<h.open_count;++i){auto& entry=h.opens[i];if(entry.count && entry.object==object){entry.close_target=target;found=true;}}return found?0U:6U;
#endif
}
}
