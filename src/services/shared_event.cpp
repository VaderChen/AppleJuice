#include "foreground_share.hpp"
#include "shared_file_lock.hpp"
#include "named_object_file_name.hpp"
#include <csignal>
#if !defined(_WIN32)
#include <signal.h>
#include <unistd.h>
#endif
#include "x64arm/shared_event.hpp"
#include "x64arm/shared_wake.hpp"
#include "x64arm/shared_wake_deferral.hpp"
#include "shared_object_lifetime.hpp"
#include "x64arm/host_services.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <array>
#include <atomic>
#include <cerrno>
#include <iomanip>
#include <sstream>
#include <map>
#include <mutex>
#include "x64arm/security_descriptor.hpp"
#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/xattr.h>
#endif
namespace x64arm {
namespace {
constexpr std::uint64_t event_magic=0x544e564552413458ULL;
constexpr std::uint64_t semaphore_magic=0x504d455352413458ULL;
constexpr std::uint64_t mutex_magic=0x5854554d52413458ULL;
constexpr std::size_t page_size=4096;
struct EventHeader {
    std::uint64_t signature{event_magic},references{};
    std::uint32_t manual{},signal{},characters{};
    std::array<char16_t,260> name{};
    std::uint32_t maximum{}; // event 原有尾端 padding；舊版 event 的欄位與大小不變。
};
static_assert(sizeof(EventHeader)==552 && offsetof(EventHeader,maximum)==548);
static_assert(sizeof(EventHeader)<=detail::named_object_page_hint_offset);
static_assert(std::atomic_ref<std::uint32_t>::is_always_lock_free);
std::uint32_t error_code(){return errno==ENOENT?2U:errno==EACCES || errno==EPERM?5U:errno==ENOMEM || errno==ENOSPC?8U:87U;}
std::string object_name(std::u16string_view name) {return detail::named_object_file_name("section-",name);}
#if !defined(_WIN32)
// 呼叫端持有命名空間鎖；只核對正在開啟的物件，不掃描或清除整個 session。
// references 無法在 SIGKILL／_exit 時遞減。macOS 的核心檔案引用查詢同時辨識
// 舊版引擎的 fd、繼承／傳輸中的 fd 及映射，無須改變已執行程序的共享格式。
int open_object_file(const std::string& session,int directory,const std::string& name,bool create,bool& created) {
    created=false;
    int file=::openat(directory,name.c_str(),O_RDWR|O_CLOEXEC|O_NOFOLLOW);
    file=detail::reopen_live_named_object(session,directory,name,file);
    if(file>=0 || errno!=ENOENT || !create)return file;
    file=::openat(directory,name.c_str(),O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);
    created=file>=0;return file;
}
#endif
}
struct SharedEventStorage {
    std::shared_ptr<SharedWake> wake;
    int directory{-1},file{-1};EventHeader* data{};std::string name;bool counted{};
    std::array<std::uint64_t,2> identity{};
    std::uint64_t exclusive_owner{};
    ~SharedEventStorage() {
#if !defined(_WIN32)
        if(data) {
            try {SharedEventLock lock(directory);if(counted && data->references && !--data->references)(void)::unlinkat(directory,name.c_str(),0);}catch(...){}
            ::munmap(data,page_size);
        }
        if(file>=0)::close(file);if(directory>=0)::close(directory);
#endif
    }
};
namespace {
// 命名空間鎖是 flock：同一個 fd 在同程序的執行緒之間不互斥。worker 也會在命名空間鎖下操作共用互斥鎖（見 windows_parallel_services.cpp），
// 協調者的「檢查可取得→取得」必須與它互斥，否則會在兩步之間被搶走（共用 mutex 尚未釋放）。所有持命名空間鎖的區段另以程序內的鎖序列化；
// 可重入（同一執行緒巢狀取鎖的既有用法不變）。
std::recursive_mutex& shared_event_process_lock(){static std::recursive_mutex value;return value;}
}
SharedEventLock::SharedEventLock(int value):descriptor(value) {
#if !defined(_WIN32)
    if(descriptor>=0)shared_event_process_lock().lock();
    struct Unlock {bool armed;~Unlock(){if(armed)shared_event_process_lock().unlock();}} unlock{descriptor>=0};
    // 診斷：X64ARM_TRACE_SHARED_LOCK_WAIT=1 每 4096 次取鎖列出累計次數、等待總時間與最長等待（區分爭用與系統呼叫成本）。
    static const bool trace_wait=std::getenv("X64ARM_TRACE_SHARED_LOCK_WAIT")!=nullptr;
    const auto started=trace_wait && descriptor>=0?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    struct WaitTrace {bool enabled;std::chrono::steady_clock::time_point started;~WaitTrace(){
        if(!enabled)return;static std::atomic<std::uint64_t> count{},total{},longest{};
        const auto waited=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-started).count());
        total.fetch_add(waited,std::memory_order_relaxed);auto previous=longest.load(std::memory_order_relaxed);while(waited>previous && !longest.compare_exchange_weak(previous,waited,std::memory_order_relaxed)){}
        const auto n=count.fetch_add(1,std::memory_order_relaxed)+1;
        if(!(n&4095))std::fprintf(stderr,"[shared-lock-wait] pid=%d n=%llu total_ms=%.1f mean_us=%.1f max_ms=%.2f\n",static_cast<int>(::getpid()),static_cast<unsigned long long>(n),static_cast<double>(total.load())/1e6,static_cast<double>(total.load())/1e3/static_cast<double>(n),static_cast<double>(longest.exchange(0))/1e6);}} wait_trace{trace_wait && descriptor>=0,started};
    if(descriptor>=0 && !detail::lock_shared_file(descriptor,LOCK_EX)){
        // 保留真正的宿主錯誤與 fd 狀態，區分生命週期、鎖循環及資源不足；
        // 不忽略失敗或在未取得鎖時繼續消耗共用物件。
        const auto error=errno;struct stat info{};const bool valid=::fstat(descriptor,&info)==0;
        throw HostCallFault("無法鎖定共用事件命名空間 fd="+std::to_string(descriptor)+
            " errno="+std::to_string(error)+" fd_valid="+std::to_string(valid)+
            " mode="+std::to_string(valid?info.st_mode:0));
    }
    unlock.armed=false;
#endif
}
SharedEventLock::~SharedEventLock(){
#if !defined(_WIN32)
    if(descriptor>=0){(void)::flock(descriptor,LOCK_UN);shared_event_process_lock().unlock();}
#endif
}
bool SharedEvent::exclusive()const noexcept{return storage_->exclusive_owner!=0;}
bool SharedEvent::manual_reset()const noexcept{return storage_->data->manual!=0;}
bool SharedEvent::signaled()const noexcept{return std::atomic_ref(storage_->data->signal).load(std::memory_order_acquire)!=0;}
std::uint32_t SharedEvent::count()const noexcept{return std::atomic_ref(storage_->data->signal).load(std::memory_order_acquire);}
std::uint32_t SharedEvent::maximum()const noexcept{return storage_->data->maximum;}
bool SharedEvent::same_object(const SharedEvent& other)const noexcept{return storage_->identity==other.storage_->identity;}
std::uint32_t SharedEvent::release(std::uint32_t increment,std::uint32_t* previous,bool saturate){
    if(storage_->data->signature!=semaphore_magic)return 6;
    if(!increment || increment>INT32_MAX)return 87;
    // 釋放不取命名空間鎖：訊號只會被取用者以原子操作扣減（try_consume），釋放只增不減，與鎖內的
    // 「檢查→取用」任意交錯都等同先後執行；maximum 建立後不變。flock 的持有者可能是建立物件等數毫秒的操作，或被排到
    // 效率核心的其他程序，釋放者（含持映射讀鎖的 worker 服務）原本平均要等約 0.5 ms，期間全部 vCPU 跟著停住。
    {std::atomic_ref signal(storage_->data->signal);auto before=signal.load(std::memory_order_acquire);std::uint32_t added;
     do{
         const auto available=maximum()-before;added=increment;
         if(added>available){if(!saturate)return 298;added=available;}
     }while(!signal.compare_exchange_weak(before,before+added,std::memory_order_acq_rel,std::memory_order_acquire));
     if(previous)*previous=before;increment=added;}
    // worker 服務內由 SharedWakeDeferral 延到放開共用映射讀鎖後才喚醒其他程序。
    if(increment && storage_->wake)notify_shared_wake(storage_->wake);return 0;
}
int SharedEvent::descriptor()const noexcept{return storage_->file;}
int SharedEvent::lock_descriptor()const noexcept{return storage_->directory;}
void SharedEvent::set(bool value){
    // 事件的設定／重設是單一字組的原子寫入，不取命名空間鎖（理由同 release）：設定落在取用者的「檢查→取用」之間等同先設定後取用
    //（已觸發的事件再設定沒有作用），重設落在其間等同取用後才重設。等待者以喚醒世代（.wake-v1 的 epoch）判斷是否要重查，
    // 先寫訊號再遞增世代即不漏喚醒，與鎖無關。
    std::atomic_ref(storage_->data->signal).store(value?1U:0U,std::memory_order_seq_cst);
    if(value && storage_->wake)notify_shared_wake(storage_->wake);
    // 診斷：X64ARM_TRACE_SHARED_EVENTS=1 時記錄跨程序事件的 Set／Reset（含毫秒時間與名稱），用來找 Set 後立即 Reset
    // 使其他程序的等待者錯過訊號的情況。預設關閉。
    static const bool trace=std::getenv("X64ARM_TRACE_SHARED_EVENTS")!=nullptr;
    if(trace){
        const auto& header=*storage_->data;std::string name;
        for(std::uint32_t n=0;n<header.characters && n<header.name.size();++n)name.push_back(header.name[n]<0x80?static_cast<char>(header.name[n]):'?');
        const auto us=static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
        std::fprintf(stderr,"[shared_event] pid=%d us=%lld op=%s manual=%u name=%s\n",static_cast<int>(::getpid()),us,value?"set":"reset",header.manual,name.c_str());
    }
}
bool SharedEvent::try_consume()noexcept{
    // 釋放與設定本來就不取命名空間鎖；取用也改成單一原子操作後，「檢查→取用」在任何交錯下都只會有一個取用者成功。
    std::atomic_ref signal(storage_->data->signal);
    if(storage_->data->signature==semaphore_magic){
        auto before=signal.load(std::memory_order_acquire);
        while(before && !signal.compare_exchange_weak(before,before-1,std::memory_order_acq_rel,std::memory_order_acquire)){}
        return before!=0;
    }
    if(manual_reset())return signal.load(std::memory_order_acquire)!=0;
    return signal.exchange(0,std::memory_order_acq_rel)!=0;
}
void SharedEvent::restore_consumed(){
    if(storage_->data->signature==semaphore_magic){(void)release(1,nullptr,true);return;}
    if(!manual_reset())set(true);
}
namespace {
std::uint64_t exclusive_event_owner(int descriptor){
#if defined(__APPLE__) || defined(__linux__)
    std::uint64_t owner=0;
#if defined(__APPLE__)
    const auto size=::fgetxattr(descriptor,"user.x64arm.exclusive-owner-v1",&owner,sizeof(owner),0,0);
#else
    const auto size=::fgetxattr(descriptor,"user.x64arm.exclusive-owner-v1",&owner,sizeof(owner));
#endif
    if(size<0 && (errno==ENODATA
#if defined(__APPLE__)
        || errno==ENOATTR
#endif
        ))return 0;
    if(size!=sizeof(owner) || !owner)throw SecurityDescriptorError{13};return owner;
#else
    (void)descriptor;return 0;
#endif
}
void set_exclusive_event_owner(int descriptor){
#if defined(__APPLE__) || defined(__linux__)
    const auto owner=static_cast<std::uint64_t>(::getpid());
#if defined(__APPLE__)
    const auto error=::fsetxattr(descriptor,"user.x64arm.exclusive-owner-v1",&owner,sizeof(owner),0,0);
#else
    const auto error=::fsetxattr(descriptor,"user.x64arm.exclusive-owner-v1",&owner,sizeof(owner),0);
#endif
    if(error)throw SecurityDescriptorError{error_code()};
#else
    (void)descriptor;throw SecurityDescriptorError{50};
#endif
}
}
static OpenSharedEvent inherit_shared_signal(const std::string& session,int descriptor,bool semaphore) {
#if defined(_WIN32)
    (void)session;(void)descriptor;(void)semaphore;return {{},50};
#else
    auto storage=std::make_shared<SharedEventStorage>();storage->file=descriptor;(void)::fcntl(descriptor,F_SETFD,FD_CLOEXEC);
    storage->directory=::open(session.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);struct stat info{};
    if(storage->directory<0 || ::fstat(storage->directory,&info) || info.st_uid!=::geteuid() || (info.st_mode&077))return {{},5};
    SharedEventLock lock(storage->directory);EventHeader header;
    if(::fstat(descriptor,&info) || !S_ISREG(info.st_mode) || info.st_uid!=::geteuid() || (info.st_mode&077) || info.st_size!=page_size || ::pread(descriptor,&header,sizeof(header),0)!=sizeof(header) || header.signature!=(semaphore?semaphore_magic:event_magic) || !header.characters || header.characters>=260 || (semaphore && (!header.maximum || header.maximum>INT32_MAX || header.signal>header.maximum)))return {{},6};
    storage->exclusive_owner=exclusive_event_owner(descriptor);
    if(storage->exclusive_owner && storage->exclusive_owner!=static_cast<std::uint64_t>(::getpid()))return {{},5};
    storage->identity={static_cast<std::uint64_t>(info.st_dev),static_cast<std::uint64_t>(info.st_ino)};
    const auto mapped=::mmap(nullptr,page_size,PROT_READ|PROT_WRITE,MAP_SHARED,descriptor,0);if(mapped==MAP_FAILED)return {{},8};
    storage->data=static_cast<EventHeader*>(mapped);storage->name=object_name(std::u16string_view(header.name.data(),header.characters));
    ++storage->data->references;storage->counted=true;storage->wake=SharedWake::open(session);return {std::make_shared<SharedEvent>(std::move(storage)),0,false};
#endif
}
static OpenSharedEvent open_shared_signal(const std::string& session,std::u16string name,bool create,bool manual,std::uint32_t initial,std::uint32_t maximum,bool semaphore,const ObjectSecurityFactory& security,bool exclusive=false) {
#if defined(_WIN32)
    (void)session;(void)name;(void)create;(void)manual;(void)initial;(void)maximum;(void)semaphore;(void)security;(void)exclusive;return {{},50};
#else
    if(name.starts_with(u"Local\\"))name.erase(0,6);
    if(name.empty() || name.size()>=260 || name.find(u'\\',name.starts_with(u"Global\\")?7:0)!=name.npos)return {{},123};
    auto storage=std::make_shared<SharedEventStorage>();storage->name=object_name(name);
    storage->directory=::open(session.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);struct stat info{};
    if(storage->directory<0 || ::fstat(storage->directory,&info) || info.st_uid!=::geteuid() || (info.st_mode&077))return {{},5};
    SharedEventLock lock(storage->directory);bool created=false;
    storage->file=open_object_file(session,storage->directory,storage->name,create,created);
    if(storage->file<0)return {{},error_code()};
    if(created) {
        if(semaphore && (!maximum || maximum>INT32_MAX || initial>maximum)){(void)::unlinkat(storage->directory,storage->name.c_str(),0);return {{},87};}
        EventHeader header;header.signature=semaphore?semaphore_magic:event_magic;header.manual=manual;header.signal=initial;header.maximum=maximum;header.characters=static_cast<std::uint32_t>(name.size());std::copy(name.begin(),name.end(),header.name.begin());
        if(::ftruncate(storage->file,page_size) || ::pwrite(storage->file,&header,sizeof(header),0)!=sizeof(header)) {const auto error=error_code();(void)::unlinkat(storage->directory,storage->name.c_str(),0);return {{},error};}
        try {if(security)set_shared_object_security(storage->file,security());if(exclusive)set_exclusive_event_owner(storage->file);}
        catch(...) {(void)::unlinkat(storage->directory,storage->name.c_str(),0);throw;}
        // 建立者即持有者：第一個從其他程序開啟的呼叫者可免完整掃描。
        detail::named_object_record_holder(storage->file,detail::named_object_page_hint_offset,::getpid(),storage->file);
    }
    if(::fstat(storage->file,&info) || !S_ISREG(info.st_mode) || info.st_uid!=::geteuid() || (info.st_mode&077) || info.st_size!=page_size)return {{},6};
    storage->exclusive_owner=exclusive_event_owner(storage->file);
    if(exclusive && !storage->exclusive_owner)return {{},87};
    if(storage->exclusive_owner && (!exclusive || storage->exclusive_owner!=static_cast<std::uint64_t>(::getpid())))return {{},5};
    storage->identity={static_cast<std::uint64_t>(info.st_dev),static_cast<std::uint64_t>(info.st_ino)};
    auto mapped=::mmap(nullptr,page_size,PROT_READ|PROT_WRITE,MAP_SHARED,storage->file,0);
    if(mapped==MAP_FAILED){const auto error=error_code();if(created)(void)::unlinkat(storage->directory,storage->name.c_str(),0);return {{},error};}
    storage->data=static_cast<EventHeader*>(mapped);const auto& header=*storage->data;
    if(header.signature!=(semaphore?semaphore_magic:event_magic) || header.characters!=name.size() || !std::equal(name.begin(),name.end(),header.name.begin()) || (semaphore && (!header.maximum || header.maximum>INT32_MAX || header.signal>header.maximum)))return {{},6};
    ++storage->data->references;storage->counted=true;storage->wake=SharedWake::open(session);
    return {std::make_shared<SharedEvent>(std::move(storage)),0,!created};
#endif
}
OpenSharedEvent inherit_shared_event(const std::string& session,int descriptor){return inherit_shared_signal(session,descriptor,false);}
OpenSharedEvent inherit_shared_semaphore(const std::string& session,int descriptor){return inherit_shared_signal(session,descriptor,true);}
OpenSharedEvent open_shared_event(const std::string& session,std::u16string name,bool create,bool manual,bool initial,const ObjectSecurityFactory& security,bool exclusive){return open_shared_signal(session,std::move(name),create,manual,initial,1,false,security,exclusive);}
OpenSharedEvent open_shared_semaphore(const std::string& session,std::u16string name,bool create,std::uint32_t initial,std::uint32_t maximum,const ObjectSecurityFactory& security){return open_shared_signal(session,std::move(name),create,false,initial,maximum,true,security);}
#if defined(__APPLE__) || defined(__linux__)
namespace {
// 物件安全描述元的行程內快取：描述元存在跨程序共享檔的延伸屬性，每次開啟物件（OpenThread、具名物件、區段）都要讀出來計算授與權限。
// 以 (裝置, inode, 種類) 為鍵、fstat 的 ctime 驗證——fsetxattr 一定更新 ctime，其他程序改了 DACL 下一次讀取就會重讀；
// 本程序的寫入另外直接移除項目。ctime 在讀屬性之前取得：讀取期間被改寫時存下的是「舊 ctime＋新內容」，下一次仍會重讀，不會留下過期內容。
// Forza Horizon 6 保護層以直接 syscall 逐一 NtOpenThread 檢查執行緒（載入期累計十幾萬次），原本每次兩次 fgetxattr 約 12 µs。
// X64ARM_OBJECT_SECURITY_CACHE=0 關閉。
struct SecurityCacheKey {
    std::uint64_t device,inode;bool thread;
    bool operator<(const SecurityCacheKey& other) const noexcept {
        return device!=other.device?device<other.device:inode!=other.inode?inode<other.inode:thread<other.thread;
    }
};
struct SecurityCacheEntry {std::int64_t seconds,nanoseconds;std::vector<std::uint8_t> bytes;};
std::mutex security_cache_mutex;
std::map<SecurityCacheKey,SecurityCacheEntry> security_cache;
bool security_cache_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_OBJECT_SECURITY_CACHE");return !value || std::string(value)!="0";}();
    return enabled;
}
bool security_cache_stamp(int descriptor,bool thread,SecurityCacheKey& key,std::int64_t& seconds,std::int64_t& nanoseconds) noexcept {
    struct stat info{};
    if(!security_cache_enabled() || ::fstat(descriptor,&info)!=0)return false;
    key={static_cast<std::uint64_t>(info.st_dev),static_cast<std::uint64_t>(info.st_ino),thread};
#if defined(__APPLE__)
    seconds=info.st_ctimespec.tv_sec;nanoseconds=info.st_ctimespec.tv_nsec;
#else
    seconds=info.st_ctim.tv_sec;nanoseconds=info.st_ctim.tv_nsec;
#endif
    return true;
}
std::vector<std::uint8_t> read_object_security(int descriptor,const char* name) {
    const auto get=[&](void* buffer,std::size_t capacity){
#if defined(__APPLE__)
        return ::fgetxattr(descriptor,name,buffer,capacity,0,0);
#else
        return ::fgetxattr(descriptor,name,buffer,capacity);
#endif
    };
    const auto absent=[]{return errno==ENODATA
#if defined(__APPLE__)
        || errno==ENOATTR
#endif
        ;};
    // 一般描述元遠小於 1 KiB：先以堆疊緩衝區一次讀出，放不下（ERANGE）才走「先問大小再讀」。
    std::array<std::uint8_t,1024> small;
    const auto direct=get(small.data(),small.size());
    if(direct>=0)return {small.begin(),small.begin()+direct};
    if(absent())return {};
    if(errno!=ERANGE)throw SecurityDescriptorError{error_code()};
    const auto size=get(nullptr,0);
    if(size<0 && absent())return {};
    if(size<0)throw SecurityDescriptorError{error_code()};
    if(size>131072)throw SecurityDescriptorError{1338};
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    const auto read=get(bytes.data(),bytes.size());
    if(read!=size)throw SecurityDescriptorError{1237};
    return bytes;
}
}
#endif
std::vector<std::uint8_t> shared_object_security(int descriptor,bool thread) {
#if defined(__APPLE__) || defined(__linux__)
    const auto name=thread?"user.x64arm.thread-security-v1":"user.x64arm.object-security-v1";
    SecurityCacheKey key{};std::int64_t seconds=0,nanoseconds=0;
    const bool cacheable=security_cache_stamp(descriptor,thread,key,seconds,nanoseconds);
    if(cacheable){
        const std::lock_guard lock(security_cache_mutex);
        if(const auto found=security_cache.find(key);found!=security_cache.end() &&
           found->second.seconds==seconds && found->second.nanoseconds==nanoseconds)return found->second.bytes;
    }
    auto bytes=read_object_security(descriptor,name);
    if(cacheable){
        const std::lock_guard lock(security_cache_mutex);
        if(security_cache.size()>=512)security_cache.clear();
        security_cache[key]=SecurityCacheEntry{seconds,nanoseconds,bytes};
    }
    return bytes;
#else
    (void)descriptor;(void)thread;throw SecurityDescriptorError{50};
#endif
}
void set_shared_object_security(int descriptor,const std::vector<std::uint8_t>& bytes,bool thread) {
#if defined(__APPLE__) || defined(__linux__)
    if(bytes.size()>131072)throw SecurityDescriptorError{8};
    const auto name=thread?"user.x64arm.thread-security-v1":"user.x64arm.object-security-v1";
#if defined(__APPLE__)
    const auto result=::fsetxattr(descriptor,name,bytes.data(),bytes.size(),0,0);
#else
    const auto result=::fsetxattr(descriptor,name,bytes.data(),bytes.size(),0);
#endif
    // 本程序的寫入直接移除快取項目（不論成功與否），不依賴 ctime 的解析度。
    {SecurityCacheKey key{};std::int64_t seconds=0,nanoseconds=0;
     if(security_cache_stamp(descriptor,thread,key,seconds,nanoseconds)){const std::lock_guard lock(security_cache_mutex);security_cache.erase(key);}}
    if(result<0)throw SecurityDescriptorError{error_code()};
#else
    (void)descriptor;(void)bytes;(void)thread;throw SecurityDescriptorError{50};
#endif
}
namespace {
struct MutexHeader {
    std::uint64_t signature{mutex_magic},references{},process{},thread{};
    std::uint32_t recursion{},abandoned{},characters{};
    std::array<char16_t,260> name{};
    // 最近一次有人探查而拿不到的宿主單調時鐘（奈秒，跨程序可比）。放在名稱之後，不改變既有欄位位置；舊版引擎的程序不會寫入，視為沒有人在等。
    std::uint64_t wanted{};
    // 私有模式：private_pid 是把擁有權留在本地狀態的程序（0 表示共用頁就是實際狀態）；promote 由想使用這個物件的其他程序設定。
    std::uint32_t private_pid{},promote{};
};
static_assert(sizeof(MutexHeader)<=detail::named_object_page_hint_offset);
namespace {
std::uint64_t mutex_wanted_now() noexcept {return ::clock_gettime_nsec_np(CLOCK_UPTIME_RAW);}
}
}
struct SharedMutexStorage {
    int directory{-1},file{-1};MutexHeader* data{};std::string name;bool counted{},lease{};
    // 釋放／放棄時推進 session 共用喚醒，讓其他程序等待這個 mutex 的協調者不必短輪詢。
    std::shared_ptr<SharedWake> wake;
    ~SharedMutexStorage(){
#if !defined(_WIN32)
        if(data){try{SharedEventLock lock(directory);if(counted && data->references && !--data->references)(void)::unlinkat(directory,name.c_str(),0);}catch(...){}::munmap(data,page_size);}
        if(file>=0)::close(file);if(directory>=0)::close(directory);
#endif
    }
};
namespace {
std::mutex mutex_cache_lock;
std::map<std::array<std::uint64_t,3>,std::weak_ptr<SharedMutexStorage>> mutex_cache;
}
int SharedMutex::descriptor()const noexcept{return storage_->file;}
int SharedMutex::lock_descriptor()const noexcept{return storage_->directory;}
bool SharedMutex::owned()const noexcept{return storage_->lease;}
void SharedMutex::detach_handles(){
#if !defined(_WIN32)
    SharedEventLock lock(storage_->directory);if(storage_->counted){if(storage_->data->references && !--storage_->data->references)(void)::unlinkat(storage_->directory,storage_->name.c_str(),0);storage_->counted=false;}
#endif
}
bool SharedMutex::available_hint(std::uint64_t thread) noexcept{
#if !defined(_WIN32)
    auto& data=*storage_->data;
    if(storage_->lease){
        if(std::atomic_ref(data.thread).load(std::memory_order_acquire)==thread)return true;
        std::atomic_ref(data.wanted).store(mutex_wanted_now(),std::memory_order_release);return false;
    }
    if(!std::atomic_ref(data.process).load(std::memory_order_acquire))return true;
    // 其他擁有者：只探測 mutex 檔本身的 ownership lease（非阻塞，不碰命名空間鎖）；可取得表示擁有者已結束，交給鎖下流程處理放棄。
    if(::flock(storage_->file,LOCK_EX|LOCK_NB)==0){(void)::flock(storage_->file,LOCK_UN);return true;}
    std::atomic_ref(data.wanted).store(mutex_wanted_now(),std::memory_order_release);
    return false;
#else
    (void)thread;return true;
#endif
}
bool SharedMutex::available_locked(std::uint64_t thread){
#if !defined(_WIN32)
    auto& data=*storage_->data;
    if(storage_->lease){if(data.thread==thread)return true;std::atomic_ref(data.wanted).store(mutex_wanted_now(),std::memory_order_release);return false;}
    if(!data.process)return true;
    // ownership lease 由核心維護；程序退出或遭終止後自動釋放，不依賴 PID 存活猜測。
    if(::flock(storage_->file,LOCK_EX|LOCK_NB)<0){if(errno==EWOULDBLOCK || errno==EAGAIN){std::atomic_ref(data.wanted).store(mutex_wanted_now(),std::memory_order_release);return false;}throw HostCallFault("無法探查共用 mutex ownership");}
    (void)::flock(storage_->file,LOCK_UN);data.process=0;data.thread=0;data.recursion=0;data.abandoned=1;return true;
#else
    (void)thread;return false;
#endif
}
bool SharedMutex::acquire_locked(std::uint64_t thread){
#if !defined(_WIN32)
    if(!available_locked(thread))throw HostCallFault("共用 mutex 尚未釋放");
    auto& data=*storage_->data;if(data.recursion==UINT32_MAX)throw HostCallFault("Mutex 遞迴持有次數超過上限");
    if(!storage_->lease){if(::flock(storage_->file,LOCK_EX|LOCK_NB)<0)throw HostCallFault("共用 mutex ownership 競爭");storage_->lease=true;}
    const bool abandoned=data.abandoned!=0;data.process=static_cast<std::uint64_t>(::getpid());data.thread=thread;++data.recursion;data.abandoned=0;return abandoned;
#else
    (void)thread;throw HostCallFault("此平台沒有共用 mutex 後端");
#endif
}
std::uint32_t SharedMutex::release_locked(std::uint64_t thread){
#if !defined(_WIN32)
    auto& data=*storage_->data;if(!storage_->lease || data.thread!=thread || !data.recursion)return 288;
    if(!--data.recursion){data.process=0;data.thread=0;storage_->lease=false;(void)::flock(storage_->file,LOCK_UN);if(storage_->wake)storage_->wake->notify();}return 0;
#else
    (void)thread;return 50;
#endif
}
bool SharedMutex::begin_private(){
#if !defined(_WIN32)
    SharedEventLock lock(storage_->directory);auto& data=*storage_->data;
    if(data.references!=1 || data.process || storage_->lease)return false;
    std::atomic_ref(data.promote).store(0,std::memory_order_release);
    std::atomic_ref(data.private_pid).store(static_cast<std::uint32_t>(::getpid()),std::memory_order_release);return true;
#else
    return false;
#endif
}
bool SharedMutex::promote_requested() const noexcept{return std::atomic_ref(storage_->data->promote).load(std::memory_order_acquire)!=0;}
void SharedMutex::end_private(){
    auto& data=*storage_->data;
    std::atomic_ref(data.private_pid).store(0,std::memory_order_release);std::atomic_ref(data.promote).store(0,std::memory_order_release);
    if(storage_->wake)storage_->wake->notify();
}
bool SharedMutex::wanted_recently(std::uint64_t window_ns) const noexcept{
#if !defined(_WIN32)
    const auto wanted=std::atomic_ref(storage_->data->wanted).load(std::memory_order_acquire);
    return wanted && mutex_wanted_now()-wanted<window_ns;
#else
    (void)window_ns;return true;
#endif
}
SharedMutexState SharedMutex::state_locked(){
#if !defined(_WIN32)
    (void)available_locked(0); // 擁有者程序已結束時，依 ownership lease 轉為 abandoned。
    const auto& data=*storage_->data;return {data.process,data.thread,data.recursion,data.abandoned!=0};
#else
    return {};
#endif
}
void SharedMutex::abandon(std::uint64_t thread){
#if !defined(_WIN32)
    SharedEventLock lock(storage_->directory);auto& data=*storage_->data;
    if(storage_->lease && data.thread==thread){data.process=0;data.thread=0;data.recursion=0;data.abandoned=1;storage_->lease=false;(void)::flock(storage_->file,LOCK_UN);if(storage_->wake)storage_->wake->notify();}
#else
    (void)thread;
#endif
}
namespace {
OpenSharedMutex open_shared_mutex_locked(const std::string& session,std::u16string name,bool create,std::uint64_t owner,std::uint32_t recursion,const ObjectSecurityFactory& security);
}
OpenSharedMutex open_shared_mutex(const std::string& session,std::u16string name,bool create,std::uint64_t owner,std::uint32_t recursion,const ObjectSecurityFactory& security,const std::function<void()>& service){
    auto result=open_shared_mutex_locked(session,std::move(name),create,owner,recursion,security);
#if !defined(_WIN32)
    // 物件仍在另一個程序的私有模式：要求它把擁有權發布到共用頁，等它解除標記後才把物件交給呼叫端（命名空間鎖已放開，對方發布時要取）。
    // 對方已結束就直接清除標記；仍在但逾時未回應（約 3 秒）同樣清除，之後依共用頁判斷。
    if(result.mutex && !result.error)result.mutex->await_shared(service);
#endif
    return result;
}
namespace {
OpenSharedMutex open_shared_mutex_locked(const std::string& session,std::u16string name,bool create,std::uint64_t owner,std::uint32_t recursion,const ObjectSecurityFactory& security){
#if defined(_WIN32)
    (void)session;(void)name;(void)create;(void)owner;(void)recursion;(void)security;return {{},50};
#else
    if(name.starts_with(u"Local\\"))name.erase(0,6);
    if(name.empty() || name.size()>=260 || name.find(u'\\',name.starts_with(u"Global\\")?7:0)!=name.npos)return {{},123};
    auto storage=std::make_shared<SharedMutexStorage>();storage->name=object_name(name);
    storage->directory=::open(session.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);struct stat info{};
    if(storage->directory<0 || ::fstat(storage->directory,&info) || info.st_uid!=::geteuid() || (info.st_mode&077))return {{},5};
    SharedEventLock lock(storage->directory);bool created=false;
    storage->file=open_object_file(session,storage->directory,storage->name,create,created);
    if(storage->file<0)return {{},error_code()};
    if(created){
        MutexHeader header;header.characters=static_cast<std::uint32_t>(name.size());std::copy(name.begin(),name.end(),header.name.begin());
        if(::ftruncate(storage->file,page_size) || ::pwrite(storage->file,&header,sizeof header,0)!=sizeof header){const auto error=error_code();(void)::unlinkat(storage->directory,storage->name.c_str(),0);return {{},error};}
        try{if(security)set_shared_object_security(storage->file,security());}catch(...){(void)::unlinkat(storage->directory,storage->name.c_str(),0);throw;}
        detail::named_object_record_holder(storage->file,detail::named_object_page_hint_offset,::getpid(),storage->file);
    }
    MutexHeader header;
    if(::fstat(storage->file,&info) || !S_ISREG(info.st_mode) || info.st_uid!=::geteuid() || (info.st_mode&077) || info.st_size!=page_size || ::pread(storage->file,&header,sizeof header,0)!=sizeof header || header.signature!=mutex_magic || header.characters!=name.size() || !std::equal(name.begin(),name.end(),header.name.begin()))return {{},6};
    const std::array key{static_cast<std::uint64_t>(::getpid()),static_cast<std::uint64_t>(info.st_dev),static_cast<std::uint64_t>(info.st_ino)};
    std::unique_lock cache_lock(mutex_cache_lock);
    std::erase_if(mutex_cache,[](const auto& item){return item.second.expired();});
    if(const auto found=mutex_cache.find(key);found!=mutex_cache.end())if(auto cached=found->second.lock()){
        if(!cached->counted){++cached->data->references;cached->counted=true;}
        return {std::make_shared<SharedMutex>(std::move(cached)),0,true};
    }
    const auto mapped=::mmap(nullptr,page_size,PROT_READ|PROT_WRITE,MAP_SHARED,storage->file,0);if(mapped==MAP_FAILED)return {{},8};
    storage->data=static_cast<MutexHeader*>(mapped);++storage->data->references;storage->counted=true;storage->wake=SharedWake::open(session);
    mutex_cache[key]=storage;cache_lock.unlock();
    auto mutex=std::make_shared<SharedMutex>(storage);
    if(created && owner){(void)mutex->acquire_locked(owner);storage->data->recursion=recursion;}
    return {std::move(mutex),0,!created};
#endif
}
}
void SharedMutex::await_shared(const std::function<void()>& service){
#if !defined(_WIN32)
    auto& data=*storage_->data;
    const auto self=static_cast<std::uint32_t>(::getpid());
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    for(unsigned attempt=0;std::chrono::steady_clock::now()<deadline;++attempt){
        const auto holder=std::atomic_ref(data.private_pid).load(std::memory_order_acquire);
        if(!holder || holder==self)return;
        if(::kill(static_cast<pid_t>(holder),0)<0 && errno==ESRCH)break;
        std::atomic_ref(data.promote).store(1,std::memory_order_release);
        if(storage_->wake && !(attempt&63))storage_->wake->notify();
        // 兩個程序可能同時開啟對方的私有 mutex，或對方正等本程序回覆 handle／權杖請求：只睡眠會互等到逾時。
        if(service && !(attempt&3))service();
        // 持有者可能正在讓路而排不到核心，無法處理這個請求。
        if((attempt&15)==15 && detail::ForegroundShare::lowering())detail::ForegroundShare::lift();
        ::usleep(200);
    }
    std::uint32_t expected=std::atomic_ref(data.private_pid).load(std::memory_order_acquire);
    if(expected && expected!=self)(void)std::atomic_ref(data.private_pid).compare_exchange_strong(expected,0,std::memory_order_acq_rel);
#else
    (void)service;
#endif
}
OpenSharedMutex inherit_shared_mutex(const std::string& session,int descriptor){
#if defined(_WIN32)
    (void)session;(void)descriptor;return {{},50};
#else
    struct Close{int fd;~Close(){::close(fd);}} incoming{descriptor};struct stat before{};MutexHeader header;
    if(::fstat(descriptor,&before) || !S_ISREG(before.st_mode) || before.st_uid!=::geteuid() || (before.st_mode&077) || before.st_size!=page_size || ::pread(descriptor,&header,sizeof header,0)!=sizeof header || header.signature!=mutex_magic || !header.characters || header.characters>=260)return {{},6};
    // 重新開啟獨立 file description；SCM_RIGHTS／繼承 fd 不可共享父程序的 ownership lease。
    auto result=open_shared_mutex(session,std::u16string(header.name.data(),header.characters),false);if(result.error)return result;
    struct stat after{};if(::fstat(result.mutex->descriptor(),&after) || before.st_dev!=after.st_dev || before.st_ino!=after.st_ino)return {{},6};return result;
#endif
}
}
