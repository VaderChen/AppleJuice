#include "shared_file_lock.hpp"
#include "x64arm/memory_limit.hpp"
#include "named_object_file_name.hpp"
#include "kmt_primary_surface.hpp"
#include "kmt_native_fence.hpp"
#include "kmt_bundle.hpp"
#include "ansi_codepage.hpp"
#include "system_object_identity.hpp"
#include "x64arm/process_identity.hpp"
#include "x64arm/gpu_memory.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/cross_architecture.hpp"
#include "x64arm/shared_event.hpp"
#include "x64arm/shared_wake.hpp"
#include "shared_object_lifetime.hpp"
#include "x64arm/windows_security_attributes.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_paths.hpp"
#include "windows_globalroot_path.hpp"
#include "x64arm/crypto.hpp"
#include "x64arm/native_font_data.hpp"
#include "x64arm/pe_section_image.hpp"
#include "../loader/pe_mapping.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <utility>
#include <thread>
#include <mutex>
#include <deque>
#include <condition_variable>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <system_error>
#if !defined(_WIN32)
#include <ctime>
#include <dirent.h>
#include <dispatch/dispatch.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "mapping_file_broker.hpp"
#endif
#if defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_vm.h>
#endif

namespace x64arm {
namespace {
constexpr std::uint64_t granularity = 65536, data_offset = 65536;
constexpr std::uint64_t magic = 0x50414d4d52413458ULL;
std::uint32_t os_error() { return errno == EACCES || errno == EPERM ? 5U : errno == ENOENT ? 2U : errno == ENOMEM || errno == ENOSPC ? 8U : 87U; }
#if !defined(_WIN32)
struct Session {
    std::filesystem::path path;
    std::shared_ptr<SharedWake> wake;
    int directory{-1},lease{-1}; bool owner{};
    // 系統的暫存目錄每日清理會刪除數天未存取、未修改的檔案；.lifetime 建立後不再寫入，長時間執行的程序（例如開著數天的 Steam）
    // 會因此失去它，之後新程序無法加入同一命名空間。參與者定期更新它的時間戳。
    dispatch_queue_t keepalive_queue{};dispatch_source_t keepalive{};
    ~Session();
};
struct DirectoryLock {
    int descriptor;
    explicit DirectoryLock(int value) : descriptor(value) {
        if (!detail::lock_shared_file(descriptor, LOCK_EX)) throw HostCallFault("無法鎖定共用映射命名空間");
    }
    ~DirectoryLock() { (void)::flock(descriptor, LOCK_UN); }
};
Session::~Session() {
    // 關閉自己的 shared lease；不可 LOCK_UN，因為尚未完成啟動的子程序
    // 可能持有相同 open-file description 的繼承副本。
    if(keepalive){dispatch_source_cancel(keepalive);dispatch_sync_f(keepalive_queue,nullptr,[](void*){});dispatch_release(keepalive);dispatch_release(keepalive_queue);}
    if(lease>=0)::close(lease);
    if(owner && directory>=0)try {
        DirectoryLock lock(directory);
        const auto probe=::openat(directory,".lifetime",O_RDWR|O_CLOEXEC|O_NOFOLLOW);
        if(probe>=0){
            if(!::flock(probe,LOCK_EX|LOCK_NB)){
                std::error_code ignored;std::filesystem::remove_all(path,ignored);
            }
            ::close(probe);
        }
    }catch(...){ /* 解構不拋例外；異常退出遺留檔案仍在私有命名空間內。 */ }
    if(directory>=0)::close(directory);
}
struct Header {
    std::uint64_t signature{magic}, size{}, references{};
    std::uint32_t protection{}, characters{};
    std::array<char16_t, 260> name{};
};
std::shared_ptr<Session> session(std::string path = {},int inherited_descriptor=-1) {
    auto result = std::make_shared<Session>();
    if (path.empty()) {
        auto pattern = (std::filesystem::temp_directory_path() / "x64arm-mapping-XXXXXX").string();
        std::vector<char> buffer(pattern.begin(), pattern.end()); buffer.push_back(0);
        const auto made = ::mkdtemp(buffer.data());
        if (!made) throw HostCallFault("無法建立共用映射命名空間");
        path = made; result->owner = true;
    }
    result->path = path;
    result->directory = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    struct stat info{};
    if (result->directory < 0 || ::fstat(result->directory, &info) || info.st_uid != ::geteuid() || (info.st_mode & 077) != 0)
        throw HostCallFault("共用映射命名空間權限無效");
    DirectoryLock lock(result->directory);
    const std::array<std::uint64_t,2> initial{UINT64_C(0x31534e4d52413458),result->owner?1U:0U};
    result->lease=::openat(result->directory,".lifetime",O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);
    if(result->lease>=0){
        if(::write(result->lease,initial.data(),sizeof(initial))!=sizeof(initial))throw HostCallFault("無法建立命名空間生命週期");
    }else if(errno==EEXIST)result->lease=::openat(result->directory,".lifetime",O_RDWR|O_CLOEXEC|O_NOFOLLOW);
    std::array<std::uint64_t,2> header{};struct stat lease_info{};
    if(result->lease<0 || ::fstat(result->lease,&lease_info) || !S_ISREG(lease_info.st_mode) || lease_info.st_uid!=::geteuid() ||
       (lease_info.st_mode&077) || lease_info.st_size!=sizeof(header) || ::pread(result->lease,header.data(),sizeof(header),0)!=sizeof(header) ||
       header[0]!=initial[0] || header[1]>1)throw HostCallFault("命名空間生命週期權限無效");
    if(inherited_descriptor>=0){
        struct stat inherited{};
        if(::fstat(inherited_descriptor,&inherited) || inherited.st_dev!=lease_info.st_dev || inherited.st_ino!=lease_info.st_ino)
            throw HostCallFault("繼承的命名空間生命週期不相符");
    }
    while(::flock(result->lease,LOCK_SH)<0)if(errno!=EINTR)throw HostCallFault("無法保留共用命名空間");
    // 只有引擎 mkdtemp 建立的命名空間可由最後一個參與者回收。
    result->owner=header[1]!=0;result->wake=SharedWake::open(path);
    (void)::futimens(result->lease,nullptr);
    result->keepalive_queue=dispatch_queue_create("x64arm.mapping.lifetime",DISPATCH_QUEUE_SERIAL);
    result->keepalive=dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER,0,0,result->keepalive_queue);
    if(result->keepalive){
        constexpr std::uint64_t interval=UINT64_C(6)*3600*NSEC_PER_SEC;
        dispatch_set_context(result->keepalive,reinterpret_cast<void*>(static_cast<std::intptr_t>(result->lease)));
        dispatch_source_set_event_handler_f(result->keepalive,[](void* context){(void)::futimens(static_cast<int>(reinterpret_cast<std::intptr_t>(context)),nullptr);});
        dispatch_source_set_timer(result->keepalive,dispatch_time(DISPATCH_TIME_NOW,static_cast<std::int64_t>(interval)),interval,60*NSEC_PER_SEC);
        dispatch_resume(result->keepalive);
    }
    return result;
}
bool reclaim_name(std::string_view name,std::string_view prefix){
    return name.size()==prefix.size()+6 && name.starts_with(prefix) &&
        std::all_of(name.begin()+static_cast<std::ptrdiff_t>(prefix.size()),name.end(),[](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='z')||(c>='A'&&c<='Z');});
}
// 建立者異常結束（SIGKILL、當機）時沒有執行 ~Session，命名空間會留在暫存目錄。
// 新 owner 建立後回收同一目錄中已無參與者的引擎自建命名空間：參與者都持有 .lifetime 的
// shared flock，程序結束時由核心釋放，因此只靠非阻塞 exclusive flock 判定，不靠 PID、年齡或容量。
// 鎖順序與 session() 相同（directory → .lifetime）；先改名為 x64arm-reclaim-* 再刪除，中斷後下次接續。
// 此回收也涵蓋全域暫存目錄；保留建立未滿 60 秒、使用中、非引擎建立或權限不符者。
void reclaim_stale_sessions(const std::filesystem::path& own) noexcept {
    try{
        struct Fd {int value;~Fd(){if(value>=0)::close(value);}};
        const auto root=own.parent_path();const auto own_name=own.filename().native();
        Fd root_fd{::open(root.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC)};if(root_fd.value<0)return;
        const auto listing_fd=::fcntl(root_fd.value,F_DUPFD_CLOEXEC,0);if(listing_fd<0)return;
        const auto listing=::fdopendir(listing_fd);if(!listing){::close(listing_fd);return;}
        std::vector<std::string> stale,tombs;
        while(const auto* entry=::readdir(listing)){
            const std::string_view name(entry->d_name);if(name==own_name)continue;
            if(reclaim_name(name,"x64arm-mapping-"))stale.emplace_back(name);else if(reclaim_name(name,"x64arm-reclaim-"))tombs.emplace_back(name);
        }
        ::closedir(listing);
        const auto now=::time(nullptr);
        for(const auto& name:stale){
            Fd folder{::openat(root_fd.value,name.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW)};struct stat info{},lease_info{},current{};
            if(folder.value<0 || ::fstat(folder.value,&info) || info.st_uid!=::geteuid() || (info.st_mode&077) || ::flock(folder.value,LOCK_EX|LOCK_NB))continue;
            Fd lease{::openat(folder.value,".lifetime",O_RDONLY|O_CLOEXEC|O_NOFOLLOW)};std::array<std::uint64_t,2> header{};
            // 標頭與 session() 寫入的 .lifetime 相同；header[1]==1 才是引擎 mkdtemp 建立的命名空間。
            if(lease.value<0 || ::fstat(lease.value,&lease_info) || !S_ISREG(lease_info.st_mode) || lease_info.st_uid!=::geteuid() || (lease_info.st_mode&077) ||
               lease_info.st_nlink!=1 || lease_info.st_size!=sizeof(header) || ::pread(lease.value,header.data(),sizeof(header),0)!=sizeof(header) ||
               header[0]!=UINT64_C(0x31534e4d52413458) || header[1]!=1 || now-lease_info.st_mtime<60 || ::flock(lease.value,LOCK_EX|LOCK_NB))continue;
            if(::fstatat(root_fd.value,name.c_str(),&current,AT_SYMLINK_NOFOLLOW) || current.st_dev!=info.st_dev || current.st_ino!=info.st_ino)continue;
            auto tomb="x64arm-reclaim-"+name.substr(name.size()-6);
            if(::renameat(root_fd.value,name.c_str(),root_fd.value,tomb.c_str()))continue;
            tombs.push_back(std::move(tomb));
        }
        for(const auto& name:tombs){
            struct stat info{};
            if(::fstatat(root_fd.value,name.c_str(),&info,AT_SYMLINK_NOFOLLOW) || !S_ISDIR(info.st_mode) || info.st_uid!=::geteuid() || (info.st_mode&077))continue;
            // remove_all 只移除符號連結本身，不走訪連結目標。
            std::error_code ignored;std::filesystem::remove_all(root/name,ignored);
        }
    }catch(...){ /* 回收失敗不影響啟動；下次建立 owner 時再試。 */ }
}
int resource_directory(const Session& ns,const char* name) {
    if(::mkdirat(ns.directory,name,0700) && errno!=EEXIST)return -1;
    const auto descriptor=::openat(ns.directory,name,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    struct stat details{};
    if(descriptor<0)return -1;
    if(::fstat(descriptor,&details) || details.st_uid!=::geteuid() || (details.st_mode&077)){::close(descriptor);errno=EACCES;return -1;}
    return descriptor;
}
// 呼叫端持有此資源目錄的發布鎖。只計入該目錄，不掃描其他工作階段。
bool resource_fits(int directory,std::uint64_t remaining){
    const auto fd=::openat(directory,".",O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    if(fd<0)return false;
    auto* stream=::fdopendir(fd);
    if(!stream){::close(fd);return false;}
    struct Close {DIR* stream;~Close(){::closedir(stream);}} close{stream};
    for(;;){
        errno=0;
        const auto* entry=::readdir(stream);
        if(!entry)return !errno;
        if(!std::strcmp(entry->d_name,".") || !std::strcmp(entry->d_name,".."))continue;
        struct stat info{};
        if(::fstatat(directory,entry->d_name,&info,AT_SYMLINK_NOFOLLOW) || !S_ISREG(info.st_mode) ||
           info.st_size<0 || static_cast<std::uint64_t>(info.st_size)>remaining)return false;
        remaining-=static_cast<std::uint64_t>(info.st_size);
    }
}
std::string immutable_resource_name(std::span<const std::uint8_t> bytes,std::string_view suffix){
    CryptoHash hash("SHA256",false,{});hash.update(bytes);std::string name;
    for(const auto byte:hash.digest()){name+="0123456789abcdef"[byte>>4];name+="0123456789abcdef"[byte&15];}
    name+=suffix;return name;
}
std::pair<std::filesystem::path,std::uint32_t> publish_immutable_resource(const Session& ns,const char* directory_name,
    std::string_view suffix,std::span<const std::uint8_t> bytes,std::uint64_t budget=0,
    const std::function<bool(int)>& verify_and_use={}) {
    struct Descriptor {int value;~Descriptor(){if(value>=0)::close(value);}};
    Descriptor directory{resource_directory(ns,directory_name)};if(directory.value<0)return {{},os_error()};
    const auto name=immutable_resource_name(bytes,suffix);
    const auto valid=[&](int fd){
        struct stat details{};if(fd<0 || ::fstat(fd,&details) || !S_ISREG(details.st_mode) || details.st_uid!=::geteuid() || (details.st_mode&0222) || static_cast<std::uint64_t>(details.st_size)!=bytes.size())return false;
        if(verify_and_use)return verify_and_use(fd);
        std::array<std::uint8_t,4096> buffer{};
        for(std::size_t offset=0;offset<bytes.size();){const auto size=std::min(buffer.size(),bytes.size()-offset);const auto got=::pread(fd,buffer.data(),size,static_cast<off_t>(offset));if(got<0 && errno==EINTR)continue;if(got!=static_cast<ssize_t>(size) || !std::equal(buffer.begin(),buffer.begin()+size,bytes.begin()+static_cast<std::ptrdiff_t>(offset)))return false;offset+=size;}
        return true;
    };
    constexpr auto flags=O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK;
    Descriptor existing{::openat(directory.value,name.c_str(),flags)};
    std::optional<DirectoryLock> lock;
    if(existing.value<0 && errno!=ENOENT)return {{},os_error()};
    if(existing.value<0 && budget){
        lock.emplace(directory.value);
        existing.value=::openat(directory.value,name.c_str(),flags);
        if(existing.value>=0)lock.reset();
        else if(errno!=ENOENT || bytes.size()>budget || !resource_fits(directory.value,budget-bytes.size()))return {{},8};
    }
    if(existing.value>=0){if(!valid(existing.value))return {{},5};}
    else {
        static std::atomic<std::uint64_t> sequence{};const auto temporary="pending-"+std::to_string(::getpid())+'-'+std::to_string(sequence++);
        Descriptor output{::openat(directory.value,temporary.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600)};
        if(output.value<0)return {{},os_error()};
        struct Cleanup {int directory;const std::string& name;~Cleanup(){::unlinkat(directory,name.c_str(),0);}} cleanup{directory.value,temporary};
        for(std::size_t offset=0;offset<bytes.size();){const auto written=::write(output.value,bytes.data()+offset,bytes.size()-offset);if(written<0 && errno==EINTR)continue;if(written<=0)return {{},os_error()};offset+=static_cast<std::size_t>(written);}
        if(::fchmod(output.value,0400))return {{},os_error()};
        const bool linked=!::linkat(directory.value,temporary.c_str(),directory.value,name.c_str(),0);
        if(!linked && errno!=EEXIST)return {{},os_error()};
        if(!linked || verify_and_use){
            Descriptor published{::openat(directory.value,name.c_str(),flags)};if(!valid(published.value))return {{},5};
        }
    }
    return {ns.path/directory_name/name,0};
}
std::string object_name(std::u16string_view name) {return detail::named_object_file_name("section-",name);}
struct MappingWindow {
    void* data{MAP_FAILED};std::uint64_t size{};
    MappingWindow(std::uint64_t bytes,int flags,int descriptor,std::uint64_t offset):size(bytes){
        data=::mmap(nullptr,static_cast<std::size_t>(size),PROT_READ|PROT_WRITE,flags,descriptor,static_cast<off_t>(offset));
    }
    ~MappingWindow(){if(data!=MAP_FAILED)::munmap(data,static_cast<std::size_t>(size));}
};
// 未具名 section 的宿主暫存檔已移除名稱：解除視窗後關閉最後一個描述元時，檔案系統才逐頁丟棄內容。成本隨大小增加
//（64 KiB 約 0.08 ms、2 MiB 約 0.5 ms），偶爾等檔案系統數十到數百毫秒，而 CloseHandle 期間全部客體執行緒都停著。
// 客體已看不到這些資源，改由單一宿主執行緒依序釋放。待釋放量有上限，超過時由呼叫端同步釋放，不讓記憶體堆積。
// X64ARM_SECTION_BACKGROUND_RELEASE=0 恢復同步釋放（對照用）。
struct SectionReaper {
    struct Item {void* data;std::size_t size;int descriptor;};
    static constexpr std::size_t byte_limit=32U*1024U*1024U,item_limit=256;
    std::mutex mutex;std::condition_variable ready;std::deque<Item> pending;std::size_t bytes{};bool started{};
    static void release(const Item& item) noexcept {
        // 先解除視窗再關閉描述元：丟棄內容發生在 close，不占用本程序的位址空間鎖。
        if(item.data!=MAP_FAILED)(void)::munmap(item.data,item.size);
        if(item.descriptor>=0)(void)::close(item.descriptor);
    }
    void push(const Item& item) noexcept {
        try{
            {
                std::lock_guard lock(mutex);
                if(pending.size()<item_limit && item.size<=byte_limit-bytes){
                    if(!started){std::thread([this]{run();}).detach();started=true;}
                    pending.push_back(item);bytes+=item.size;ready.notify_one();return;
                }
            }
        }catch(...){}
        release(item);
    }
    [[noreturn]] void run() noexcept {
        for(;;){
            Item item;
            {std::unique_lock lock(mutex);ready.wait(lock,[&]{return !pending.empty();});item=pending.front();pending.pop_front();}
            release(item);
            std::lock_guard lock(mutex);bytes-=item.size;
        }
    }
    static bool enabled(){
        static const bool value=[]{const auto* text=std::getenv("X64ARM_SECTION_BACKGROUND_RELEASE");return !text || std::string_view(text)!="0";}();
        return value;
    }
    // 刻意不解構：程序結束時由系統回收，避免與仍在執行的宿主執行緒互等。
    static SectionReaper& instance(){static auto* const value=new SectionReaper;return *value;}
};
#include "windows_image_section_storage.inc"
static_assert(image_record_offset+image_record_size<=detail::named_object_mapping_hint_offset && detail::named_object_mapping_hint_offset+sizeof(detail::NamedObjectHolderHint)<=data_offset);
constexpr off_t native_fence_record_offset=image_record_offset+image_record_size;
struct NativeFenceRecord {
    static constexpr std::uint64_t magic=UINT64_C(0x31464b4d52413458);
    std::uint64_t signature{magic};
    std::uint32_t flags{},reserved{};
    std::array<std::uint8_t,KmtNativeFence::private_size> private_data{};
};
constexpr off_t composition_record_offset=native_fence_record_offset+sizeof(NativeFenceRecord);
struct CompositionRecord {
    static constexpr std::uint64_t magic=UINT64_C(0x31504d4f43413458);
    std::uint64_t signature{magic};
    std::uint64_t luid{};
};
constexpr std::uint32_t composition_access=3;
constexpr std::uint64_t composition_reserved_size=4096;
constexpr off_t fence_anchor_offset=composition_record_offset+sizeof(CompositionRecord);
struct FenceAnchorRecord {
    static constexpr std::uint64_t magic=UINT64_C(0x31414b4d52413458);
    std::uint64_t signature{magic};
    std::uint64_t id{};
};
constexpr off_t bundle_fence_offset=fence_anchor_offset+sizeof(FenceAnchorRecord);
using BundleFences=std::array<std::uint64_t,kmt_bundle::maximum_members>;
static_assert(bundle_fence_offset+sizeof(BundleFences)<=detail::named_object_mapping_hint_offset);

std::string fence_anchor_name(std::uint64_t id){return "kmt-fence-"+std::to_string(id);}

// 呼叫者持有共同命名空間鎖。原生 fence 存在於 sandbox 專用的宿主檔名，客體名稱無法解析到它。
bool change_fence_pin(const Session& space,std::uint64_t id,bool retain){
    const auto name=fence_anchor_name(id);
    mapping_detail::Fd file{::openat(space.directory,name.c_str(),O_RDWR|O_CLOEXEC|O_NOFOLLOW)};
    struct stat info{};
    Header header{};
    FenceAnchorRecord anchor{};
    if(file.value<0 || ::fstat(file.value,&info) || !S_ISREG(info.st_mode) || info.st_uid!=::geteuid() || (info.st_mode&077) ||
       ::pread(file.value,&header,sizeof(header),0)!=sizeof(header) || header.signature!=magic || header.characters || !header.references ||
       ::pread(file.value,&anchor,sizeof(anchor),fence_anchor_offset)!=sizeof(anchor) || anchor.signature!=FenceAnchorRecord::magic || anchor.id!=id)
        return false;
    if(!retain && header.references==1)return ::unlinkat(space.directory,name.c_str(),0)==0;
    if(retain && header.references==UINT64_MAX)return false;
    if(retain)++header.references;
    else --header.references;
    return ::pwrite(file.value,&header,sizeof(header),0)==sizeof(header);
}

struct Mapping {
    std::shared_ptr<KmtPrimarySurface> primary;
    std::optional<NativeFenceRecord> fence;
    std::uint64_t fence_anchor{};
    BundleFences bundle_fences{};
    std::uint64_t composition_luid{};
    // ID3D12Device::CreateSharedHandle：控制代碼共用的圖形物件（只在本程序有效）；最後一個控制代碼關閉時釋放它持有的參照。
    std::shared_ptr<void> graphics_share;bool graphics_sync{};
    std::shared_ptr<Session> name_space;
    std::shared_ptr<void> file_lifetime;
    std::string name;
    std::u16string path;
    int descriptor{-1},file_descriptor{-1};
    std::unique_ptr<mapping_detail::Broker> broker;
    std::shared_ptr<MappingWindow> window;
    std::uint64_t size{};
    std::uint32_t protection{};
    bool named{}, counted{}, persistent{};
    std::weak_ptr<MemoryBacking> backing;
    std::optional<PeSectionImage> image;
    bool kmt_bundle() const {return (protection&x64arm::kmt_bundle::storage_type)!=0;}
    std::u16string_view object_type() const {return composition_luid?u"Composition":graphics_share?(graphics_sync?u"DxgkSharedSyncObject":u"DxgkSharedResource"):kmt_bundle()?u"DxgkSharedBundleObject":u"Section";}
    ~Mapping() {
        const auto endpoint=broker?broker->name:std::string{};broker.reset();
        if ((counted || !endpoint.empty()) && descriptor >= 0) {
            try {
                DirectoryLock lock(name_space->directory); Header header{};
                if(!endpoint.empty()){
                    mapping_detail::FileRecord record{};
                    if(::pread(descriptor,&record,sizeof(record),mapping_detail::file_record_offset)==sizeof(record) && record.signature==mapping_detail::file_magic){
                        for(auto& entry:record.endpoints)if(std::string_view(entry.data(),strnlen(entry.data(),entry.size()))==endpoint)entry.fill(0);
                        (void)::pwrite(descriptor,&record,sizeof(record),mapping_detail::file_record_offset);
                    }
                }
                if (counted && ::pread(descriptor, &header, sizeof(header), 0) == sizeof(header) && header.signature == magic && header.references) {
                    --header.references;
                    if (header.references || persistent) (void)::pwrite(descriptor, &header, sizeof(header), 0);
                    else {
                        if(kmt_bundle()){
                            (void)::pwrite(descriptor,&header,sizeof(header),0);
                            for(const auto id:bundle_fences)if(id)(void)change_fence_pin(*name_space,id,false);
                        }
                        if(named || fence_anchor)(void)::unlinkat(name_space->directory,name.c_str(),0);
                    }
                }
            } catch (...) { /* 解構不拋例外；程序異常結束的檔案留待 session 清理。 */ }
        }
        // 具名、檔案或 KMT section 的描述元參與其他程序的存活判定與檔案語義，維持同步關閉。
        if(descriptor>=0 && !named && !fence_anchor && !kmt_bundle() && !composition_luid && !fence && file_descriptor<0 && endpoint.empty() && SectionReaper::enabled()){
            SectionReaper::Item item{MAP_FAILED,0,descriptor};
            if(window && window.use_count()==1 && window->data!=MAP_FAILED){
                item.data=std::exchange(window->data,MAP_FAILED);item.size=static_cast<std::size_t>(window->size);
            }
            SectionReaper::instance().push(item);return;
        }
        if(file_descriptor>=0)::close(file_descriptor);
        if (descriptor >= 0) ::close(descriptor);
    }
    // 關閉 handle 只移除表格項目、不取跨程序命名空間鎖、不停止轉送端點、也不同步釋放大塊映射。
    bool plain_close() const {
        return SectionReaper::enabled() && !primary && !fence && !fence_anchor && !composition_luid && !broker && !named && !counted && !persistent &&
            file_descriptor<0 && !kmt_bundle() && !file_lifetime;
    }
};
int mapping_window_flags(const Mapping& object){
    return object.file_descriptor>=0 && (object.protection&0xffU)!=4 && (object.protection&0xffU)!=0x40U?MAP_PRIVATE:MAP_SHARED;
}
// 呼叫者持有 namespace 鎖。舊 MemoryBacking 自行保留原映射，不搬移已發布的位址。
std::uint32_t refresh_mapping_window(Mapping& object,const Header& header){
    if(header.signature!=magic || !header.size || header.size>maximum_memory_limit || header.size<object.size)return 6;
    if(header.size==object.size)return 0;
    if(object.image)return 6;
    auto window=std::make_shared<MappingWindow>(header.size,mapping_window_flags(object),
        object.file_descriptor>=0?object.file_descriptor:object.descriptor,object.file_descriptor>=0?0:data_offset);
    if(window->data==MAP_FAILED)return os_error();
    object.window=std::move(window);object.size=header.size;object.backing.reset();return 0;
}
std::uint32_t refresh_mapping_size(Mapping& object){
    if(object.primary)return 0;
    DirectoryLock lock(object.name_space->directory);Header header{};
    if(::pread(object.descriptor,&header,sizeof(header),0)!=sizeof(header))return 6;
    return refresh_mapping_window(object,header);
}
// 呼叫者持有 namespace 鎖；檔案資料與 section 中繼資料分開管理。
std::uint32_t attach_mapping_file(Mapping& object,mapping_detail::FileRecord& record,int source=-1){
    if(record.signature!=mapping_detail::file_magic)return 0;
    object.file_descriptor=source>=0?::fcntl(source,F_DUPFD_CLOEXEC,0):mapping_detail::receive(object.name_space->path,record);
    if(object.file_descriptor<0)return 6;
    const auto end=std::find(record.path.begin(),record.path.end(),char16_t{});
    if(end==record.path.end())return 6;object.path.assign(record.path.begin(),end);
    auto slot=std::find_if(record.endpoints.begin(),record.endpoints.end(),[](const auto& entry){return entry[0]==0;});
    if(slot==record.endpoints.end())return 8;
    object.broker=std::make_unique<mapping_detail::Broker>(object.name_space->path,object.file_descriptor);
    std::copy(object.broker->name.begin(),object.broker->name.end(),slot->begin());
    if(::pwrite(object.descriptor,&record,sizeof(record),mapping_detail::file_record_offset)!=sizeof(record))return os_error();
    return 0;
}
struct MappingFileInput {int descriptor;std::u16string path;std::shared_ptr<void> lifetime;};
struct Opened { std::shared_ptr<Mapping> mapping; std::uint32_t error{}; bool existed{}; };
struct KmtMappingOptions {
    std::uint64_t fence{};
    BundleFences bundle{};
};
Opened open_mapping(const std::shared_ptr<Session>& ns, std::u16string_view name, std::uint64_t size, std::uint32_t protection, bool create,const std::vector<std::uint8_t>& security,const MappingFileInput* file=nullptr,std::size_t image_limit=GuestMemory::capacity_limit,std::span<const std::uint8_t> initial={},bool internal=false,const KmtMappingOptions& kmt={}) {
    if (name.size() >= 260 || name.find(u'\\', name.starts_with(u"Local\\") ? 6 : name.starts_with(u"Global\\") ? 7 : 0) != std::u16string_view::npos)
        return {{}, 123};
    auto result = std::make_shared<Mapping>(); result->name_space = ns; result->named = !name.empty();
    // 全命名空間鎖同時涵蓋 open / reference / unlink，避免 last-close 與再 open 競態。
    DirectoryLock lock(ns->directory);
    // 匿名 section 名稱含出生識別：pid 重用時不會開到被強制結束的舊程序留下、仍有人持有的同名檔。
    // fork 後的子程序沿用快取時 pid 會不同，以 pid 為鍵重新查詢。
    thread_local std::uint32_t birth_pid{};thread_local std::uint64_t birth{};
    if(const auto pid=static_cast<std::uint32_t>(::getpid());birth_pid!=pid){birth=process_identity::query(pid).identity.birth;birth_pid=pid;}
    result->name = result->named ? object_name(name) : "anonymous-" + std::to_string(::getpid()) + "-" + std::to_string(birth) + "-" + std::to_string(reinterpret_cast<std::uintptr_t>(result.get()));
    if(internal){result->name="table-"+result->name;result->persistent=true;} // 與客體可開啟的命名 section 分離。
    if(kmt.fence){if(internal || result->named || file)return {{},87};result->name=fence_anchor_name(kmt.fence);}
    bool created = false;
    if (create) {
        result->descriptor = ::openat(ns->directory, result->name.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
        created = result->descriptor >= 0;
        if (!created && errno != EEXIST) return {{}, os_error()};
    }
    if (result->descriptor < 0) result->descriptor = ::openat(ns->directory, result->name.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if(!created && result->named && !internal) {
        result->descriptor=detail::reopen_live_named_object(ns->path.string(),ns->directory,result->name,result->descriptor);
        if(result->descriptor<0 && errno==ENOENT && create) {
            result->descriptor=::openat(ns->directory,result->name.c_str(),O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);
            created=result->descriptor>=0;
        }
    }
    if (result->descriptor < 0) return {{}, os_error()};
    struct PendingName {
        int directory;const std::string& name;bool enabled;
        ~PendingName(){if(enabled)(void)::unlinkat(directory,name.c_str(),0);}
    } pending{ns->directory,result->name,created};
    Header header{};
    if (created) {
        std::shared_ptr<MappingWindow> image_source;
        if(protection&0x1000000U) {
            const auto fail_image=[&](std::uint32_t error)->Opened{(void)::unlinkat(ns->directory,result->name.c_str(),0);return {{},error};};
            if(!file)return fail_image(87);
            struct stat info{};if(::fstat(file->descriptor,&info) || info.st_size<=0 || static_cast<std::uint64_t>(info.st_size)>UINT32_MAX)return fail_image(193);
            auto raw=std::make_shared<MappingWindow>(static_cast<std::uint64_t>(info.st_size),MAP_PRIVATE,file->descriptor,0);
            if(raw->data==MAP_FAILED)return fail_image(os_error());
            try{result->image=parse_pe_section_image({static_cast<const std::uint8_t*>(raw->data),static_cast<std::size_t>(raw->size)},image_limit);}
            catch(const std::invalid_argument&){return fail_image(193);}
            if(protection&0x10000000U)for(auto& range:result->image->ranges)range.permissions&=~permission(Access::Execute);
            if(std::any_of(result->image->ranges.begin(),result->image->ranges.end(),[](const auto& r){return r.shared && (r.permissions&6U)==6U;}))return fail_image(50);
            size=result->image->image_size;
            image_source=std::move(raw);
        }
        if (!size || size > maximum_memory_limit) { (void)::unlinkat(ns->directory,result->name.c_str(),0);return {{},87}; }
        header.size = (size + 4095) & ~UINT64_C(4095); header.protection = protection; header.characters = static_cast<std::uint32_t>(name.size());
        std::copy(name.begin(), name.end(), header.name.begin());
        if (::ftruncate(result->descriptor, static_cast<off_t>(data_offset + header.size)) || ::pwrite(result->descriptor, &header, sizeof(header), 0) != sizeof(header)) {
            const auto error = os_error(); (void)::unlinkat(ns->directory,result->name.c_str(),0);return {{},error};
        }
        try{set_shared_object_security(result->descriptor,security);}catch(...){(void)::unlinkat(ns->directory,result->name.c_str(),0);throw;}
        if(result->image && !write_image_section(result->descriptor,*result->image,
            {static_cast<const std::uint8_t*>(image_source->data),static_cast<std::size_t>(image_source->size)})){
            const auto error=os_error();(void)::unlinkat(ns->directory,result->name.c_str(),0);return {{},error};}
        // 建立者即持有者：其他程序開啟這個具名 section 時先核對此提示，免完整掃描。
        detail::named_object_record_holder(result->descriptor,detail::named_object_mapping_hint_offset,::getpid(),result->descriptor);
    } else {
        struct stat info{};
        if (::fstat(result->descriptor,&info) || !S_ISREG(info.st_mode) || info.st_uid != ::geteuid() || (info.st_mode & 077) ||
            ::pread(result->descriptor,&header,sizeof(header),0) != sizeof(header) || header.signature != magic ||
            header.characters != name.size() || !std::equal(name.begin(),name.end(),header.name.begin()) ||
            !header.size || header.size > maximum_memory_limit || static_cast<std::uint64_t>(info.st_size) < data_offset + header.size)
            return {{}, 6};
    }
    result->size = header.size; result->protection = header.protection;
    if((header.protection&0x1000000U) && !result->image){result->image=read_image_section(result->descriptor,header.size);if(!result->image)return {{},6};}
    mapping_detail::FileRecord record{};
    if(created && file){
        struct stat info{};
        if(file->path.size()>=record.path.size() || ::fstat(file->descriptor,&info) || !S_ISREG(info.st_mode)){(void)::unlinkat(ns->directory,result->name.c_str(),0);return {{},87};}
        record.signature=mapping_detail::file_magic;record.device=static_cast<std::uint64_t>(info.st_dev);record.inode=info.st_ino;
        std::copy(file->path.begin(),file->path.end(),record.path.begin());result->file_lifetime=file->lifetime;
    }else if(::pread(result->descriptor,&record,sizeof(record),mapping_detail::file_record_offset)!=sizeof(record))return {{},6};
    if(const auto error=attach_mapping_file(*result,record,created && file?file->descriptor:-1)){
        if(created)(void)::unlinkat(ns->directory,result->name.c_str(),0);return {{},error};
    }
    const bool file_backed=result->file_descriptor>=0 && !result->image;
    const auto map_flags=file_backed && (header.protection&0xffU)!=4 && (header.protection&0xffU)!=0x40U?MAP_PRIVATE:MAP_SHARED;
    result->window=std::make_shared<MappingWindow>(header.size,map_flags,
        file_backed?result->file_descriptor:result->descriptor,file_backed?0:data_offset);
    if (result->window->data == MAP_FAILED) {
        const auto error = os_error();if(created)(void)::unlinkat(ns->directory,result->name.c_str(),0);return {{},error};
    }
    if(created && !initial.empty()){
        if(initial.size()>header.size)return {{},87};
        std::memcpy(result->window->data,initial.data(),initial.size());
    }
    if(kmt.fence){
        FenceAnchorRecord anchor;
        if(created){
            anchor.id=kmt.fence;
            if(::pwrite(result->descriptor,&anchor,sizeof(anchor),fence_anchor_offset)!=sizeof(anchor))return {{},os_error()};
        }else if(create || !header.references ||
                 ::pread(result->descriptor,&anchor,sizeof(anchor),fence_anchor_offset)!=sizeof(anchor) ||
                 anchor.signature!=FenceAnchorRecord::magic || anchor.id!=kmt.fence)return {{},6};
        result->fence_anchor=anchor.id;
    }
    struct Pins {
        const Session& space;
        BundleFences held{};
        bool published{};
        ~Pins(){if(!published)for(const auto id:held)if(id)(void)change_fence_pin(space,id,false);}
    } pins{*ns};
    if(result->kmt_bundle()){
        if(created){
            for(std::size_t i=0;i<kmt.bundle.size();++i){
                const auto id=kmt.bundle[i];
                if(id && !change_fence_pin(*ns,id,true))return {{},6};
                pins.held[i]=id;
            }
            result->bundle_fences=pins.held;
            if(::pwrite(result->descriptor,&result->bundle_fences,sizeof(BundleFences),bundle_fence_offset)!=sizeof(BundleFences))return {{},os_error()};
        }else if(!header.references ||
                 ::pread(result->descriptor,&result->bundle_fences,sizeof(BundleFences),bundle_fence_offset)!=sizeof(BundleFences))return {{},6};
    }
    if (result->named || kmt.fence || result->kmt_bundle()) {
        if(header.references==UINT64_MAX)return {{},8};
        ++header.references;
        if (::pwrite(result->descriptor,&header,sizeof(header),0) != sizeof(header)) return {{},os_error()};
        result->counted = true;
    }
    if(!result->named && !kmt.fence)(void)::unlinkat(ns->directory,result->name.c_str(),0);
    pins.published=true;
    pending.enabled=false;return {std::move(result),0,!created};
}
std::shared_ptr<MemoryBacking> backing(const std::shared_ptr<Mapping>& mapping) {
    if (auto current = mapping->backing.lock()) return current;
    // 原生執行的共享標記保留軟體排序屏障，不以硬體 TSO 授權決定生命期。
    // 檔案區段可擴張，舊 backing 保留原視窗；Windows 禁止截短仍被映射的檔案，宿主端若
    // 截短，原生 MMU 視窗的 SIGBUS 由既有故障處理器轉成客體故障，不影響其他頁。先前把檔案映射標成受檢存取，
    // 只要有一個可寫的檔案 view，整個程序就掉到受檢記憶體模式並重編全部模組（Steam 的 browser／utility 各有
    // 一個 4 MiB／516 KiB 的讀寫檔案映射）。X64ARM_FILE_MAPPING_CHECKED=1 回到受檢存取以供對照。
    static const bool file_checked=[] {const auto* value=std::getenv("X64ARM_FILE_MAPPING_CHECKED");return value && std::string_view(value)=="1";}();
    const bool file_backed=mapping->file_lifetime || mapping->file_descriptor>=0;
    struct Owner {std::shared_ptr<Mapping> object;std::shared_ptr<MappingWindow> window;};
    auto owner=std::make_shared<Owner>(Owner{mapping,mapping->window});
    auto result = std::make_shared<MemoryBacking>(owner,std::span(static_cast<std::uint8_t*>(owner->window->data),static_cast<std::size_t>(owner->window->size)),
        !file_backed || !file_checked?MemoryBacking::ExternalAccess::StableShared:MemoryBacking::ExternalAccess::Checked);
    mapping->backing = result; return result;
}
bool allows(std::uint32_t protection, std::uint32_t access) {
    if(protection&0x1000000U)return !(access&~0xf003fU);
    if (!(access & 0x3fU) || (access & ~0xf003fU)) return false;
    const auto mode = protection & 0xffU;
    if((access&0x20U) && mode!=0x20U && mode!=0x40U && mode!=0x80U)return false;
    return mode == 4 || mode==0x40U || ((mode == 2 || mode == 8 || mode==0x20U || mode==0x80U) && !(access & 2));
}
#endif
}
struct RetainedFileMapping {
#if !defined(_WIN32)
    std::shared_ptr<Mapping> object;
    std::uint32_t access;
#endif
};
std::shared_ptr<const RetainedFileMapping> retain_kmt_primary_mapping(const std::shared_ptr<KmtPrimarySurface>& primary){
#if !defined(_WIN32)
    if(!primary || !primary->pixels)return {};
    auto mapping=std::make_shared<Mapping>();
    mapping->primary=primary;
    mapping->size=primary->length;
    mapping->protection=4;
    mapping->window=std::make_shared<MappingWindow>(primary->length,MAP_SHARED,primary->descriptor,KmtPrimarySurface::pixel_offset);
    if(mapping->window->data==MAP_FAILED)throw std::bad_alloc();
    return std::make_shared<RetainedFileMapping>(RetainedFileMapping{std::move(mapping),6U});
#else
    (void)primary;return {};
#endif
}
std::shared_ptr<KmtPrimarySurface> kmt_primary_from_mapping(const std::shared_ptr<const RetainedFileMapping>& mapping){
#if !defined(_WIN32)
    return mapping?mapping->object->primary:nullptr;
#else
    (void)mapping;return {};
#endif
}
bool is_kmt_primary_mapping(const std::shared_ptr<const RetainedFileMapping>& mapping){
#if !defined(_WIN32)
    return mapping && mapping->object->primary!=nullptr;
#else
    (void)mapping;return false;
#endif
}
struct FileMappingState {
#if !defined(_WIN32)
    struct Table {std::u16string generation;std::shared_ptr<Mapping> object;};
    using Handle=RetainedFileMapping;
    struct View { std::shared_ptr<Mapping> object; std::uint64_t size{}, offset{}; bool copy{},dib{}; std::uint32_t protection{}; bool placeholder{}; };
    std::shared_ptr<Session> name_space,module_files;
    std::map<std::uint64_t,Handle> handles;
    std::map<std::uint64_t,View> views;
    std::map<std::u16string,Table> tables;
    std::map<std::pair<dev_t,ino_t>,std::weak_ptr<KmtNativeFence>> fences;
#endif
};
bool detail::initialize_pe_pages(const FileMappingState* state,std::span<std::uint8_t> destination,
                                 std::span<const std::uint8_t> source,PePageMirror mirror) noexcept {
#if defined(__APPLE__) && defined(__aarch64__)
    static const bool enabled=[]{
        const auto* value=std::getenv("X64ARM_PE_SHARED_PAGES");
        return !value || std::string_view(value)!="0";
    }();
    // 每個 Chromium 程序都載入多個 1～4 MiB 的唯讀區段。1 MiB 的核對成本低於 1 ms，與載入器的批次映射門檻一致。
    constexpr std::size_t minimum=1024U*1024U,budget=512U*1024*1024;
    if(!enabled || !state || !state->name_space || !state->name_space->owner ||
       source.size()<minimum || source.size()>budget || source.size()!=destination.size())return false;
    const auto mask=static_cast<std::size_t>(::getpagesize())-1;
    const auto start=(-reinterpret_cast<std::uintptr_t>(destination.data()))&mask;
    const auto count=(source.size()-start)&~mask;
    if(count<minimum)return false;
    // 僅使用引擎私有、不可改寫的工作階段檔案。以重定位後的內容識別，
    // 從同一描述元核對所有位元組。原始 DLL 被改寫或截短不會影響已載入的客體。
    const auto pages=source.subspan(start,count);
    try{
        const auto use=[&](int fd){
            MappingWindow window(count,MAP_PRIVATE,fd,0);
            if(window.data==MAP_FAILED || std::memcmp(window.data,pages.data(),count))return false;
            // 目的範圍只含尚未發布的私人完整宿主頁。保留私人寫入語義，
            // MMU 之後仍從相同 backing 建立別名；前後不完整的頁面單獨複製。
            const auto base=reinterpret_cast<mach_vm_address_t>(window.data);
            if(mach_vm_copy(mach_task_self(),base,count,
                            reinterpret_cast<mach_vm_address_t>(destination.data()+start))!=KERN_SUCCESS)return false;
            // 兩個私人副本都取自同一份已核對的不可變快照。客體日後改保護並寫入時，
            // 不能改變宿主查詢用的原始索引。未對齊、未涵蓋或有差異時保留解析結果。
            if(mirror.bytes.size()>=minimum && mirror.offset>=start && mirror.offset-start<count){
                const auto offset=mirror.offset-start;
                const auto address=reinterpret_cast<mach_vm_address_t>(mirror.bytes.data());
                const auto length=std::min(mirror.bytes.size(),count-offset)&~mask;
                static const bool trace=[] {const auto* value=std::getenv("X64ARM_TRACE_MODULES");return value && std::string_view(value)=="1";}();
                bool copied=false;
                if(length && !((offset|address)&mask) &&
                   !std::memcmp(mirror.bytes.data(),pages.data()+offset,length)){
                    // 失敗時既有副本仍是相同內容，無須放棄客體映射。
                    copied=mach_vm_copy(mach_task_self(),base+offset,length,address)==KERN_SUCCESS;
                }
                if(trace)std::fprintf(stderr,"pe_table_bytes=%zu aligned=%d pe_table_vm_copy=%zu\n",
                                      mirror.bytes.size(),!((offset|address)&mask),copied?length:0);
            }
            return true;
        };
        if(publish_immutable_resource(*state->name_space,"pe-pages",".bin",pages,budget,use).second)return false;
        std::memcpy(destination.data(),source.data(),start);
        std::memcpy(destination.data()+start+count,source.data()+start+count,source.size()-start-count);
        return true;
    }catch(...){return false;}
#else
    (void)state;(void)destination;(void)source;(void)mirror;return false;
#endif
}
#if !defined(_WIN32)
namespace {
std::size_t fence_page_size(){
    return std::max<std::size_t>(static_cast<std::size_t>(::getpagesize()),KmtNativeFence::page_size);
}
std::pair<dev_t,ino_t> fence_section_identity(const Mapping& section){
    struct stat info{};
    if(::fstat(section.descriptor,&info))throw HostCallFault("無法讀取原生 fence 區段身分");
    return {info.st_dev,info.st_ino};
}
std::uint32_t attach_fence_storage(KmtNativeFence& fence,const std::shared_ptr<Mapping>& section){
    struct Owner {
        std::shared_ptr<Mapping> section;
        std::shared_ptr<MappingWindow> monitor;
        std::shared_ptr<GpuMemoryReservation> reservation;
        std::shared_ptr<void> metal;
    };
    const auto page=fence_page_size();
    auto owner=std::make_shared<Owner>();
    owner->section=section;
    owner->monitor=std::make_shared<MappingWindow>(page,MAP_PRIVATE|MAP_ANON,-1,0);
    if(owner->monitor->data==MAP_FAILED)return 0xc0000017U;
    const auto current=std::span(static_cast<std::uint8_t*>(section->window->data),page);
    const auto monitor=std::span(static_cast<std::uint8_t*>(owner->monitor->data),page);
    std::uint64_t gpu{};
    const auto& record=*section->fence;
    if(!(record.flags&KmtNativeFence::no_gpu_access)){
        const std::array ranges={KmtPageRange{current,0,page},KmtPageRange{monitor,0,page}};
        // Metal 的 deallocator 個別持有兩個宿主映射，避免與 Metal owner 形成循環。
        auto pages=std::make_shared<std::pair<std::shared_ptr<MappingWindow>,std::shared_ptr<MappingWindow>>>(
            section->window,owner->monitor);
        owner->metal=make_kmt_resident_buffers(ranges,pages);
        if(!owner->metal)return 0xc00000bbU;
        owner->reservation=reserve_gpu_memory(2*page);
        if(!owner->reservation)return 0xc0000017U;
        gpu=owner->reservation->address();
    }
    fence.storage={owner,current,gpu};
    fence.local_monitor=std::construct_at(reinterpret_cast<std::uint64_t*>(monitor.data()),UINT64_MAX);
    fence.monitor_address=gpu?gpu+page:0;
    fence.section=section;
    fence.wake=section->name_space->wake;
    fence.flags=record.flags;
    fence.private_data=record.private_data;
    return 0;
}
}
#endif
std::uint32_t WindowsServices::create_kmt_fence_section(GuestMemory& memory,const std::shared_ptr<KmtNativeFence>& fence,std::uint64_t value){
#if !defined(_WIN32)
    (void)mapping_session();
    const auto security=synchronization_descriptor(memory,0);
    const auto [anchor,error]=allocate_luid();
    if(error)return error==8?0xc0000017U:0xc0000185U;
    auto opened=open_mapping(mappings_->name_space,u"",fence_page_size(),4,true,security.bytes,nullptr,
                             GuestMemory::capacity_limit,{},false,{.fence=anchor});
    if(!opened.mapping)return opened.error==8?0xc0000017U:0xc0000185U;
    const auto& section=opened.mapping;
    NativeFenceRecord record;
    record.flags=fence->flags;
    record.private_data=fence->private_data;
    if(!section_write(section->descriptor,native_fence_record_offset,
                      {reinterpret_cast<const std::uint8_t*>(&record),sizeof(record)}))return 0xc0000185U;
    section->fence=record;
    if(const auto status=attach_fence_storage(*fence,section))return status;
    std::construct_at(fence->current_value(),value);
    std::erase_if(mappings_->fences,[](const auto& entry){return entry.second.expired();});
    mappings_->fences.emplace(fence_section_identity(*section),fence);
    return 0;
#else
    (void)memory;(void)fence;(void)value;return 0xc00000bbU;
#endif
}
std::uint32_t WindowsServices::share_kmt_fence_section(GuestMemory& memory,const KmtNativeFence& fence,
                                                      std::uint64_t attributes,std::uint32_t desired,std::uint64_t& handle){
#if !defined(_WIN32)
    if(!fence.section)return 0xc000000dU;
    bool inherit=false;
    if(attributes){
        const unsigned unit=x86_?4U:8U;
        const auto field=[&](unsigned offset){return memory.load(GuestAddress{attributes+offset},static_cast<std::uint8_t>(unit*8));};
        if(memory.load(GuestAddress{attributes},32)!=6U*unit)return 0xc000000dU;
        const auto flags=memory.load(GuestAddress{attributes+3*unit},32);
        if(field(unit) || field(2*unit) || field(4*unit) || field(5*unit) || (flags&~0x42U))return 0xc00000bbU;
        inherit=(flags&2U)!=0;
    }
    return kmt_fence_handle(fence.section,inherit,desired,handle);
#else
    (void)memory;(void)fence;(void)attributes;(void)desired;(void)handle;return 0xc00000bbU;
#endif
}
std::uint32_t WindowsServices::kmt_fence_handle(const std::shared_ptr<void>& section,bool inherit,
                                               std::uint32_t desired,std::uint64_t& handle){
#if !defined(_WIN32)
    if(mappings_->handles.size()>=4096)return 0xc0000017U;
    const auto id=runtime_.allocate_wait_handle();
    const auto access=(desired&0xf0003U)|4U;
    mappings_->handles.emplace(id,FileMappingState::Handle{std::static_pointer_cast<Mapping>(section),access});
    try{runtime_.handle_flags.emplace(id,inherit?1U:0U);}
    catch(...){mappings_->handles.erase(id);throw;}
    handle=id;
    return 0;
#else
    (void)section;(void)inherit;(void)desired;(void)handle;return 0xc00000bbU;
#endif
}
std::uint32_t WindowsServices::open_kmt_fence_section(std::uint64_t handle,std::shared_ptr<KmtNativeFence>& fence,std::uint32_t& access){
#if !defined(_WIN32)
    if(!mapping_handle(handle))return 0xc0000008U;
    const auto& entry=mappings_->handles.at(handle);
    if(!entry.object->fence)return 0xc0000008U;
    if(!(entry.access&4U))return 0xc0000022U;
    access=entry.access&3U;
    std::erase_if(mappings_->fences,[](const auto& item){return item.second.expired();});
    auto& cached=mappings_->fences[fence_section_identity(*entry.object)];
    fence=cached.lock();
    if(!fence){
        auto opened=std::make_shared<KmtNativeFence>();
        if(const auto status=attach_fence_storage(*opened,entry.object))return status;
        opened->object=gui_.next_kmt_object++;
        cached=opened;
        fence=std::move(opened);
    }
    return 0;
#else
    (void)handle;(void)fence;(void)access;return 0xc00000bbU;
#endif
}
bool same_readonly_module_store(const std::shared_ptr<FileMappingState>& left,
                                const std::shared_ptr<FileMappingState>& right) noexcept {
    if (!left || !right) return left == right;
#if !defined(_WIN32)
    // 比對分支可沿用同一個唯讀內建 PE 來源；命名空間、handle、view 與表仍具可變狀態。
    return left == right && left->module_files && !left->name_space &&
           left->handles.empty() && left->views.empty() && left->tables.empty();
#else
    return false;
#endif
}
std::uint32_t WindowsServices::process_image_source(std::uint64_t handle,ProcessImageSource& source){
#if !defined(_WIN32)
    if(!mappings_)return 6;
    const auto found=mappings_->handles.find(handle);if(found==mappings_->handles.end())return 6;
    if(!(found->second.access&8U))return 5;
    const auto& object=found->second.object;
    if(!object->image)return 193;
    const auto& image=*object->image;
    if((object->protection&0x10000000U) || (image.characteristics&0x2000U))return 193;
    if(std::any_of(image.ranges.begin(),image.ranges.end(),[](const auto& range){return range.shared && (range.permissions&permission(Access::Write));}))return 50;
    std::array<std::uint64_t,2> marker{};struct stat info{};
    if(::pread(object->descriptor,marker.data(),sizeof(marker),image_record_offset+510*8)!=sizeof(marker) ||
       marker[0]!=image_source_magic || marker[1]!=image.file_size || !marker[1] ||
       ::fstat(object->descriptor,&info) || static_cast<std::uint64_t>(info.st_size)!=data_offset+object->size+marker[1])return 13;
    source={object->descriptor,data_offset+object->size,marker[1],static_cast<std::uint16_t>(image.machine),
        static_cast<std::uint16_t>(image.subsystem),object->path,object};
    return 0;
#else
    (void)handle;(void)source;return 50;
#endif
}
std::optional<WindowsServices::ObjectMetadata> WindowsServices::mapping_object_metadata(std::uint64_t handle)const{
#if !defined(_WIN32)
    if(!mappings_)return {};const auto at=mappings_->handles.find(handle);if(at==mappings_->handles.end())return {};const auto& object=at->second.object;
    ObjectMetadata out;out.access=at->second.access;out.identity=std::hash<std::string>{}(object->name);
    out.system_key=detail::descriptor_object_key(detail::system_object_type_index(object->object_type()),object->descriptor);
    if(object->composition_luid)out.identity=object->composition_luid;
    if(detail::object_metadata_counts_skipped)return out;
    for(const auto& [h,item]:mappings_->handles){
        (void)h;
        if(object->composition_luid?item.object->composition_luid==object->composition_luid:item.object->name==object->name)++out.handles;
    }
    out.pointers=out.handles;for(const auto& [address,view]:mappings_->views){(void)address;if(view.object->name==object->name)++out.pointers;}return out;
#else
    (void)handle;return {};
#endif
}
std::optional<WindowsServices::MappingViewInfo> WindowsServices::mapping_view_info(std::uint64_t address) const {
#if !defined(_WIN32)
    if(!mappings_)return std::nullopt;
    const auto next=mappings_->views.upper_bound(address);if(next==mappings_->views.begin())return std::nullopt;
    const auto& [base,view]=*std::prev(next);
    if(address-base<view.size)return MappingViewInfo{base,view.size,view.protection};
#else
    (void)address;
#endif
    return std::nullopt;
}
std::u16string WindowsServices::mapped_file_name(std::uint64_t address) const {
    std::u16string path;
    if(const auto* image=module_image(address,true);image && !image->private_code)path=image->path;
#if !defined(_WIN32)
    else if(mappings_){auto view=mappings_->views.upper_bound(address);if(view!=mappings_->views.begin()){--view;if(address-view->first<view->second.size)path=view->second.object->path;}}
#endif
    if(path.empty())return {};
    std::replace(path.begin(),path.end(),u'/',u'\\');
    // 映射物件保存開啟時的名稱；GLOBALROOT／卷 GUID／延伸 DOS 都可能到這裡。
    // 先沿用檔案 provider 的卷解析，不能把合法的裝置前綴送入 DOS-only 正規化。
    if(auto resolved=detail::globalroot_file_path(std::u16string_view(path),true);!resolved.empty())path=std::move(resolved);
    if(path.starts_with(u"\\??\\"))path=u"\\\\?\\"+path.substr(4);
    if(const auto volume=windows_volume_letter(std::u16string_view(path)))return windows_device_name(static_cast<char16_t>(volume))+u"\\"+path.substr(49);
    if(path.starts_with(u"\\\\?\\")){
        auto prefix=path.substr(4,4);for(auto& c:prefix)c=windows_path_upper(c);
        path=prefix==u"UNC\\"?u"\\\\"+path.substr(8):path.substr(4);
    }
    if(path.starts_with(u"\\Device\\"))return path;
    if(path.starts_with(u"\\\\"))return u"\\Device\\Mup\\"+path.substr(2);
    path=normalized_windows_path(path,runtime_.current_directory);
    // DOS 代號可改綁，卷掛載點也不一定對應字面的磁碟代號。內建映像或已移除檔案
    // 無法再解析時保留既有名稱語義，仍核對目前代號與卷身分的關係。
    const auto location=filesystem_.volume_location(utf16_to_utf8(path),true);
    if(!location.error){auto relative=utf8_to_utf16(location.path);std::replace(relative.begin(),relative.end(),u'/',u'\\');return windows_device_name(static_cast<char16_t>(location.volume))+u"\\"+relative;}
    if(path.size()>2 && path[1]==u':'){
        auto volume=windows_path_upper(path[0]);const auto state=filesystem_.volume_state();
        if(const auto alias=state.drives.find(static_cast<char>(volume));alias!=state.drives.end())volume=static_cast<char16_t>(alias->second);
        return windows_device_name(volume)+path.substr(2);
    }
    return {};
}
bool WindowsServices::shared_mapping_page(std::uint64_t address) const {
#if !defined(_WIN32)
    if(!mappings_) return false;
    const auto next=mappings_->views.upper_bound(address);
    if(next==mappings_->views.begin()) return false;
    const auto& [base,view]=*std::prev(next);
    if(address-base>=view.size)return false;
    if(view.object->image){
        for(const auto& range:view.object->image->ranges)if(address-base>=range.rva && address-base-range.rva<range.size)return range.shared && (range.permissions&permission(Access::Write));
        return false;
    }
    return !view.copy;
#else
    (void)address;return false;
#endif
}
std::string WindowsServices::mapping_session() {
    if(!runtime_.network.external_io)throw HostCallFault("共用映射不支援 deterministic compare");
#if !defined(_WIN32)
    if (!mappings_) mappings_ = std::make_shared<FileMappingState>();
    if (!mappings_->name_space) {mappings_->name_space = session();reclaim_stale_sessions(mappings_->name_space->path);}
    // session 可先於 initialize 建立或匯入；正式檔案系統建立後才完成一次掛載。
    if(!initialized_ || filesystem_.shared_session()==mappings_->name_space->path.native())return mappings_->name_space->path.string();
    const auto fonts=resource_directory(*mappings_->name_space,"fonts");
    if(fonts<0){const auto error=std::error_code(errno,std::generic_category());throw HostCallFault("無法準備共用字型檔案目錄："+error.message()+" (errno="+std::to_string(error.value())+")");}::close(fonts);
    filesystem_.mount_readonly("C:/Windows/Fonts/X64ARM",mappings_->name_space->path/"fonts");
    filesystem_.set_shared_session(mappings_->name_space->path.string());
    return mappings_->name_space->path.string();
#else
    return {};
#endif
}
std::shared_ptr<SharedWake> WindowsServices::mapping_wake() const {
#if !defined(_WIN32)
    return mappings_ && mappings_->name_space?mappings_->name_space->wake:nullptr;
#else
    return {};
#endif
}
int WindowsServices::open_network_state_directory(const char* resource) {
    (void)mapping_session();
#if !defined(_WIN32)
    return resource_directory(*mappings_->name_space,resource);
#else
    return -1;
#endif
}
int WindowsServices::mapping_session_descriptor() {
    (void)mapping_session();
#if !defined(_WIN32)
    return mappings_->name_space->lease;
#else
    return -1;
#endif
}
void WindowsServices::set_mapping_session(const std::string& path,int inherited_descriptor) {
    if(!runtime_.network.external_io)throw HostCallFault("共用映射不支援 deterministic compare");
#if !defined(_WIN32)
    if (mappings_ && mappings_->name_space) throw std::invalid_argument("不能替換已使用的共用映射命名空間");
    if(!mappings_)mappings_ = std::make_shared<FileMappingState>();
    mappings_->name_space = session(path,inherited_descriptor);
    (void)mapping_session();
#else
    (void)path;(void)inherited_descriptor;
#endif
}
#if !defined(_WIN32)
namespace {
// 小型字型維持一般配置；共用映射以整頁計，且多占一個 VM 區段。
constexpr std::size_t shared_font_minimum=256U*1024U;
// 已發布資源的唯讀映射；檔案不存在、屬性不符或內容不同時回傳空值，由呼叫端沿用原本的配置。
NativeFontBytes map_font_resource(const std::filesystem::path& path,std::span<const std::uint8_t> expected){
    const int descriptor=::open(path.c_str(),O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);if(descriptor<0)return {};
    struct stat details{};void* data=MAP_FAILED;
    if(!::fstat(descriptor,&details) && S_ISREG(details.st_mode) && details.st_uid==::geteuid() && !(details.st_mode&0222) &&
       static_cast<std::uint64_t>(details.st_size)==expected.size())
        data=::mmap(nullptr,expected.size(),PROT_READ,MAP_PRIVATE,descriptor,0);
    ::close(descriptor);if(data==MAP_FAILED)return {};
    const auto size=expected.size();
    std::shared_ptr<const void> owner(data,[size](const void* address){::munmap(const_cast<void*>(address),size);});
    if(std::memcmp(data,expected.data(),size))return {};
    return std::make_shared<const NativeFontData>(std::move(owner),std::span(static_cast<const std::uint8_t*>(data),size),true);
}
}
#endif
NativeFontBytes WindowsServices::shared_font_bytes(std::vector<std::uint8_t> bytes) {
#if !defined(_WIN32)
    if(bytes.size()>=shared_font_minimum && runtime_.network.external_io){
        (void)mapping_session();
        if(auto mapped=map_font_resource(mappings_->name_space->path/"fonts"/immutable_resource_name(bytes,".ttf"),bytes))return mapped;
    }
#endif
    return native_font_bytes(std::move(bytes));
}
FileInformation WindowsServices::publish_font_file(NativeFontBytes& contents) {
    if(!contents || contents->empty() || contents->size()>native_font_file_limit)return {{},{},87};
#if !defined(_WIN32)
    (void)mapping_session();
    const auto [path,error]=publish_immutable_resource(*mappings_->name_space,"fonts",".ttf",{contents->data(),contents->size()});
    if(error)return {{},{},error};
    if(!contents->shared() && contents->size()>=shared_font_minimum)if(auto mapped=map_font_resource(path,{contents->data(),contents->size()})){
        native_font_file_shared(contents,mapped);contents=std::move(mapped);
    }
    return filesystem_.information("C:/Windows/Fonts/X64ARM/"+path.filename().string());
#else
    return {{},{},50};
#endif
}
std::uint32_t WindowsServices::publish_module_file(std::u16string_view guest_path,std::span<const std::uint8_t> bytes,
                                                   std::filesystem::path* source) {
#if !defined(_WIN32)
    if(bytes.empty())return 87;
    if(!mappings_)mappings_=std::make_shared<FileMappingState>();
    // 主映像載入早於 CLI 的共享 namespace 交接；不可因此提早占用該 namespace。
    // 生成模組另持有相同 Session 生命週期契約的私有儲存，檔案 I/O 仍走共用 provider。
    if(!mappings_->module_files){mappings_->module_files=session();reclaim_stale_sessions(mappings_->module_files->path);}
    const auto [path,error]=publish_immutable_resource(*mappings_->module_files,"modules",".dll",bytes);
    if(error)return error;
    filesystem_.mount_readonly_file(utf16_to_utf8(guest_path),path);
    if(source)*source=path;
    return 0;
#else
    (void)guest_path;(void)bytes;(void)source;return 50;
#endif
}

std::size_t WindowsServices::mapping_handle_count() const {
#if !defined(_WIN32)
    return mappings_?mappings_->handles.size():0;
#else
    return 0;
#endif
}
void WindowsServices::append_mapping_handles(std::vector<std::uint64_t>& handles) const {
#if !defined(_WIN32)
    if(mappings_)for(const auto& [handle,item]:mappings_->handles){(void)item;handles.push_back(handle);}
#else
    (void)handles;
#endif
}
std::u16string WindowsServices::mapping_object_name(std::uint64_t handle) const {
#if !defined(_WIN32)
    if(mapping_handle(handle)){
        const auto& object=*mappings_->handles.at(handle).object;if(!object.named)return {};
        Header header{};if(::pread(object.descriptor,&header,sizeof(header),0)!=sizeof(header) || header.signature!=magic || header.characters>header.name.size())throw HostCallFault("Section 名稱儲存損壞");
        return {header.name.data(),header.characters};
    }
#else
    (void)handle;
#endif
    return {};
}
std::shared_ptr<const RetainedFileMapping> WindowsServices::retain_mapping_object(std::uint64_t handle,std::uint64_t& size) const {
#if !defined(_WIN32)
    if(mappings_){
        const auto found=mappings_->handles.find(handle);
        if(found!=mappings_->handles.end() && !found->second.object->image && !found->second.object->fence &&
           !found->second.object->composition_luid && !found->second.object->graphics_share && !found->second.object->kmt_bundle()){
            size=found->second.object->size;
            return std::make_shared<RetainedFileMapping>(found->second);
        }
    }
#else
    (void)handle;(void)size;
#endif
    return {};
}
bool WindowsServices::mapping_handle(std::uint64_t handle) const {
#if !defined(_WIN32)
    return mappings_ && mappings_->handles.contains(handle);
#else
    (void)handle; return false;
#endif
}
std::u16string_view WindowsServices::mapping_object_type(std::uint64_t handle) const {
#if !defined(_WIN32)
    if(mappings_){
        const auto found=mappings_->handles.find(handle);
        if(found!=mappings_->handles.end())return found->second.object->object_type();
    }
#else
    (void)handle;
#endif
    return {};
}
std::uint32_t WindowsServices::mapping_security_location(std::uint64_t handle,std::uint32_t needed,std::vector<std::uint8_t>*& local,int& native,int& lock){
#if !defined(_WIN32)
    if(!mappings_ || !mappings_->handles.contains(handle))return 6;const auto& item=mappings_->handles.at(handle);if((item.access&needed)!=needed)return 5;
    // 檔案與 pagefile Section 均已使用共享物件紀錄；匿名檔案映射不能另讀空的本機 DACL。
    local=nullptr;native=item.object->descriptor;lock=item.object->name_space->directory;return 0;
#else
    (void)handle;(void)needed;(void)local;(void)native;(void)lock;return 50;
#endif
}
bool WindowsServices::export_mapping_handle(std::uint64_t handle,InheritedHandle& output) const {
#if !defined(_WIN32)
    if(!mappings_)return false;const auto found=mappings_->handles.find(handle);if(found==mappings_->handles.end())return false;
    output.type=2;output.access=found->second.access;output.descriptor=found->second.object->descriptor;output.lifetime=found->second.object;return true;
#else
    (void)handle;(void)output;return false;
#endif
}
void WindowsServices::import_mapping_handle(const InheritedHandle& input) {
#if !defined(_WIN32)
    (void)mapping_session();auto object=std::make_shared<Mapping>();object->descriptor=input.descriptor;object->name_space=mappings_->name_space;
    (void)::fcntl(input.descriptor,F_SETFD,FD_CLOEXEC);DirectoryLock lock(object->name_space->directory);Header header;struct stat info{};
    if(::fstat(input.descriptor,&info) || !S_ISREG(info.st_mode) || info.st_uid!=::geteuid() || (info.st_mode&077) || ::pread(input.descriptor,&header,sizeof(header),0)!=sizeof(header) || header.signature!=magic || header.characters>=260 || !header.size || header.size>maximum_memory_limit || static_cast<std::uint64_t>(info.st_size)<data_offset+header.size || (input.access&~0xf001fU))throw HostCallFault("繼承的共用映射無效");
    object->size=header.size;object->protection=header.protection;object->named=header.characters!=0;
    if(header.protection&0x1000000U){object->image=read_image_section(input.descriptor,header.size);if(!object->image)throw HostCallFault("繼承的映像 Section 中繼資料無效");}
    object->name=object_name(std::u16string_view(header.name.data(),header.characters));
    mapping_detail::FileRecord record{};
    if(::pread(input.descriptor,&record,sizeof(record),mapping_detail::file_record_offset)!=sizeof(record) || attach_mapping_file(*object,record))throw HostCallFault("無法匯入檔案映射描述符");
    NativeFenceRecord fence_record{};
    if(::pread(input.descriptor,&fence_record,sizeof(fence_record),native_fence_record_offset)!=sizeof(fence_record))
        throw HostCallFault("無法讀取繼承區段的 fence 標記");
    if(fence_record.signature==NativeFenceRecord::magic){
        using Fence=KmtNativeFence;
        constexpr auto shared=Fence::shared|Fence::nt_security;
        constexpr auto flags=shared|Fence::no_signal|Fence::no_wait|Fence::no_gpu_access;
        if(object->named || record.signature || object->image || header.protection!=4 ||
           header.size!=fence_page_size() || fence_record.reserved || (fence_record.flags&~flags) ||
           (fence_record.flags&shared)!=shared || !kmt_native_access(fence_record.flags) ||
           (input.access&~0xf0007U) || ((input.access&3U)&~kmt_native_access(fence_record.flags)))
            throw HostCallFault("繼承的原生 fence 區段無效");
        object->fence=fence_record;
        FenceAnchorRecord anchor{};
        if(::pread(input.descriptor,&anchor,sizeof(anchor),fence_anchor_offset)!=sizeof(anchor))
            throw HostCallFault("無法讀取繼承的原生 fence 身分");
        if(anchor.signature==FenceAnchorRecord::magic){
            object->name=fence_anchor_name(anchor.id);
            struct stat linked{};
            if(!anchor.id || !header.references || ::fstatat(object->name_space->directory,object->name.c_str(),&linked,AT_SYMLINK_NOFOLLOW) ||
               linked.st_dev!=info.st_dev || linked.st_ino!=info.st_ino)
                throw HostCallFault("繼承的原生 fence 身分不符");
            object->fence_anchor=anchor.id;
        }
    }
    CompositionRecord composition{};
    if(::pread(input.descriptor,&composition,sizeof(composition),composition_record_offset)!=sizeof(composition))
        throw HostCallFault("無法讀取繼承區段的合成表面標記");
    if(composition.signature==CompositionRecord::magic){
        if(object->named || record.signature || object->image || object->fence || header.protection!=4 ||
           header.size!=composition_reserved_size || !composition.luid || (input.access&~composition_access))
            throw HostCallFault("繼承的合成表面物件無效");
        object->composition_luid=composition.luid;
    }else{
        const bool file_backed=object->file_descriptor>=0 && !object->image;
        const auto flags=file_backed && (header.protection&0xffU)!=4 && (header.protection&0xffU)!=0x40U?MAP_PRIVATE:MAP_SHARED;
        object->window=std::make_shared<MappingWindow>(header.size,flags,file_backed?object->file_descriptor:input.descriptor,file_backed?0:data_offset);
        if(object->window->data==MAP_FAILED)throw HostCallFault("無法匯入繼承的共用映射");
    }
    if(object->kmt_bundle() && (header.protection!=(kmt_bundle::storage_type|4U) || !header.references || record.signature ||
       object->image || object->fence || object->composition_luid || header.size>kmt_bundle::maximum_bytes ||
       ::pread(input.descriptor,&object->bundle_fences,sizeof(BundleFences),bundle_fence_offset)!=sizeof(BundleFences)))
        throw HostCallFault("繼承的 KMT 封裝物件無效");
    if(object->named || object->fence_anchor || object->kmt_bundle()){
        if(header.references==UINT64_MAX)throw HostCallFault("繼承映射引用超出上限");
        ++header.references;
        if(::pwrite(input.descriptor,&header,sizeof(header),0)!=sizeof(header))throw HostCallFault("無法更新繼承映射引用");
        object->counted=true;
    }
    mappings_->handles.emplace(input.handle,FileMappingState::Handle{std::move(object),input.access});
#else
    (void)input;throw HostCallFault("此平台不支援繼承映射");
#endif
}
bool WindowsServices::close_mapping(std::uint64_t handle) {
#if !defined(_WIN32)
    if (!mappings_) return false;
    return mappings_->handles.erase(handle) != 0;
#else
    (void)handle; return false;
#endif
}
bool WindowsServices::plain_mapping_handle(std::uint64_t handle) const {
#if !defined(_WIN32)
    if(!mappings_)return false;
    const auto found=mappings_->handles.find(handle);
    return found!=mappings_->handles.end() && found->second.object && found->second.object->plain_close();
#else
    (void)handle;return false;
#endif
}
std::uint64_t WindowsServices::map_shared_table(GuestMemory& memory,std::u16string_view family,std::u16string_view generation,std::span<const std::uint8_t> bytes,bool writable,const std::function<void()>& publish,std::u16string_view previous_generation){
#if defined(_WIN32)
    (void)memory;(void)family;(void)generation;(void)bytes;(void)writable;(void)publish;(void)previous_generation;last_error_=50;return 0;
#else
    (void)mapping_session();
    if(family.empty() || generation.empty() || family.size()+generation.size()+1>=260 || mappings_->handles.size()>=4096){last_error_=87;return 0;}
    if(!mappings_->tables.contains(std::u16string(family)) && mappings_->tables.size()>=64){last_error_=8;return 0;}
    auto& slot=mappings_->tables[std::u16string(family)];
    auto object=slot.generation==generation?slot.object:std::shared_ptr<Mapping>{};
    bool created=false;
    if(!object){
        const auto name=std::u16string(family)+u":"+std::u16string(generation);
        const auto security=synchronization_descriptor(memory,0);
        auto opened=open_mapping(mappings_->name_space,name,bytes.size(),4,!bytes.empty(),security.bytes,nullptr,
                                 GuestMemory::capacity_limit,bytes,true);
        if(opened.error){last_error_=opened.error;return 0;}
        created=!opened.existed;object=std::move(opened.mapping);
    }
    struct Rollback {std::shared_ptr<Mapping> object;bool pending;~Rollback(){if(pending)object->persistent=false;}} rollback{object,created};
    FileMappingState::Table next{std::u16string(generation),object};
    const auto handle=runtime_.allocate_wait_handle();mappings_->handles.emplace(handle,FileMappingState::Handle{object,0xf001fU});
    struct Close {FileMappingState& state;std::uint64_t handle;~Close(){state.handles.erase(handle);}} close{*mappings_,handle};
    const auto address=map_file_view(memory,handle,writable?2U:1U,0,0);
    if(address){
        try{if(publish)publish();}catch(...){(void)unmap_file_view(memory,address);throw;}
        std::swap(slot,next); // 舊 view 持有舊區段；新的 table 不覆寫它。
        rollback.pending=false;
        if(!previous_generation.empty() && previous_generation!=generation){
            const auto retired="table-"+object_name(std::u16string(family)+u":"+std::u16string(previous_generation));
            DirectoryLock lock(mappings_->name_space->directory);(void)::unlinkat(mappings_->name_space->directory,retired.c_str(),0);
        }
    }
    return address;
#endif
}
std::uint64_t WindowsServices::map_file_view(GuestMemory& memory,std::uint64_t id,std::uint32_t access,std::uint64_t offset,std::uint64_t size,std::uint64_t address,bool dib,bool copy_override,bool replace_placeholder,const VirtualAddressRequirements* requirements){
#if !defined(_WIN32)
    if(!runtime_.network.external_io)throw HostCallFault("共用映射不支援 deterministic compare");
    if(mappings_){
        const auto found=mappings_->handles.find(id);
        if(found!=mappings_->handles.end())return map_file_view(memory,found->second,access,offset,size,address,dib,copy_override,replace_placeholder,requirements);
    }
    last_error_=6;
#else
    (void)memory;(void)id;(void)access;(void)offset;(void)size;(void)address;(void)dib;(void)copy_override;(void)replace_placeholder;(void)requirements;last_error_=50;
#endif
    return 0;
}
std::uint64_t WindowsServices::map_file_view(GuestMemory& memory,const RetainedFileMapping& handle,std::uint32_t access,std::uint64_t offset,std::uint64_t size,std::uint64_t address,bool dib,bool copy_override,bool replace_placeholder,const VirtualAddressRequirements* requirements){
    const auto fail=[&](std::uint32_t error){last_error_=error;return UINT64_C(0);};
#if defined(_WIN32)
    (void)memory;(void)handle;(void)access;(void)offset;(void)size;(void)address;(void)dib;(void)copy_override;(void)replace_placeholder;(void)requirements;return fail(50);
#else
    if(!runtime_.network.external_io)throw HostCallFault("共用映射不支援 deterministic compare");
    if(handle.object->fence || handle.object->composition_luid || handle.object->graphics_share || handle.object->kmt_bundle())return fail(6);
    const auto alignment=replace_placeholder?UINT64_C(4096):granularity;if(offset%alignment)return fail(1132);
    if(!allows(handle.object->protection,access) || ((access&0x1fU)&~handle.access))return fail(5);
    if((access&0x20U) && !(handle.access&0x28U))return fail(5);
    auto object=handle.object;if(const auto error=refresh_mapping_size(*object))return fail(error);
    if(object->image && (offset || replace_placeholder || dib))return fail(50);
    if(offset>=object->size || size>object->size-offset)return fail(87);
    if(object->image)size=object->size;
    if(!size)size=object->size-offset;size=(size+4095)&~UINT64_C(4095);const bool fixed=address!=0;
    const auto limit=user_address_limit();
    const auto align=requirements && requirements->alignment?std::max(alignment,requirements->alignment):alignment;
    const auto low=requirements?std::max(granularity,requirements->lowest):granularity;
    const auto high=requirements && requirements->highest?std::min(limit-1,requirements->highest):limit-1;
    if((align&(align-1)) || low>high || size>high-low+1 || (fixed && requirements && (requirements->lowest || requirements->highest || requirements->alignment)))return fail(87);
    const auto align_up=[&](std::uint64_t value){return value>UINT64_MAX-(align-1)?UINT64_MAX:(value+align-1)&~(align-1);};
    auto placeholder=runtime_.virtual_regions.end();
    if(replace_placeholder){
        placeholder=runtime_.virtual_regions.find(address);
        if(!fixed || dib || placeholder==runtime_.virtual_regions.end() || !placeholder->second.placeholder || placeholder->second.size!=size)return fail(487);
    }
    if(!address && object->image){
        const auto preferred=object->image->preferred_base;
        if(preferred>=low && preferred<=high && size<=high+1-preferred && !(preferred%align))address=preferred;
    }
    if(!address)address=align_up(requirements?low:runtime_.next_virtual);
    for(;;){
        if(address%align || address<low || address>high || size>high+1-address)return fail(487);
        const auto end=address+size;std::uint64_t conflict_end=0;
        // MEM_RESERVE 的空頁仍佔用虛擬位址；section view 不能覆蓋私人保留區。
        const auto next=runtime_.virtual_regions.upper_bound(address);
        if(next!=runtime_.virtual_regions.begin()){
            const auto previous=std::prev(next);
            if(previous!=placeholder && previous->first+previous->second.size>address)conflict_end=previous->first+previous->second.size;
        }
        if(next!=runtime_.virtual_regions.end() && next->first<end)conflict_end=std::max(conflict_end,next->first+next->second.size);
        auto mapped=memory.query(GuestAddress{address});if(!mapped)mapped=memory.next_mapping(GuestAddress{address});
        if(mapped && mapped->base.value<end)conflict_end=std::max(conflict_end,mapped->base.value+mapped->size);
        if(!conflict_end)break;
        if(fixed)return fail(487);
        address=align_up(conflict_end);
    }
    if(object->image){
        std::uint64_t needed=0;for(const auto& range:object->image->ranges)needed+=range.size;
        if(needed>memory.remaining_capacity() || runtime_.virtual_regions.size()>=65536)return fail(8);
        bool reservation=false,region=false,record=false;
        try{
            const auto mode=0x1000000U|0x80U;
            const auto inserted=mappings_->views.emplace(address,FileMappingState::View{object,size,0,true,false,mode,false});
            if(!inserted.second)return fail(487);record=true;
            const auto reserved=runtime_.virtual_regions.emplace(address,VirtualRegion{size,0x80U,false,false});
            if(!reserved.second){mappings_->views.erase(address);return fail(487);}region=true;
            memory.reserve_virtual_range(GuestAddress{address},size);reservation=true;
            for(const auto& range:object->image->ranges){
                const GuestAddress at{address+range.rva};const bool shared=range.shared && (range.permissions&permission(Access::Write));
                if(shared)memory.map_shared(at,range.size,range.permissions,backing(object),range.rva);
                else{
                    const auto* data=static_cast<const std::uint8_t*>(object->window->data)+range.rva;
                    memory.map(at,range.size,range.permissions,{data,range.size});
                    if(range.permissions&permission(Access::Write))memory.make_copy_on_write(at,range.size,range.permissions);
                }
            }
            if(!fixed)runtime_.next_virtual=(address+size+granularity-1)&~(granularity-1);
            return address;
        }catch(...){
            if(reservation){memory.discard(GuestAddress{address},size);memory.release_virtual_range(GuestAddress{address},size);}
            if(region)runtime_.virtual_regions.erase(address);if(record)mappings_->views.erase(address);
            try{throw;}catch(const std::bad_alloc&){return fail(8);}catch(const MemoryFault&){return fail(487);}catch(const std::invalid_argument&){return fail(487);}
        }
    }
    if(size>memory.remaining_capacity())return fail(8);
    if(access&0x20U)return fail(50); // 外部共享可執行頁尚無跨程序程式碼失效協定。
    try {
        const bool copy=(access&3U)==1 || copy_override;const auto permissions=static_cast<Permissions>((copy || (access&3U)?read_write:permission(Access::Read))|((access&0x20U)?permission(Access::Execute):0));
        // 先配置記錄；map_shared 失敗時回滾，不遺留無法 Unmap 的映射。
        const auto mode=copy?8U:(access&2U)?4U:2U;
        const auto inserted=mappings_->views.emplace(address,FileMappingState::View{object,size,offset,copy,dib,(access&0x20U)?mode<<4:mode,replace_placeholder});if(!inserted.second)return fail(487);
        try{
            if(copy){memory.map_shared(GuestAddress{address},static_cast<std::size_t>(size),permission(Access::Read),backing(object),static_cast<std::size_t>(offset));try{memory.make_copy_on_write(GuestAddress{address},static_cast<std::size_t>(size),permissions);}catch(...){memory.discard(GuestAddress{address},static_cast<std::size_t>(size));throw;}}
            else memory.map_shared(GuestAddress{address},static_cast<std::size_t>(size),permissions,backing(object),static_cast<std::size_t>(offset));
        }catch(...){mappings_->views.erase(inserted.first);throw;}
        if(replace_placeholder){placeholder->second.placeholder=false;placeholder->second.replaced_placeholder=true;placeholder->second.protection=mode;}
        if(!fixed)runtime_.next_virtual=(address+size+granularity-1)&~(granularity-1);return address;
    }catch(const std::bad_alloc&){return fail(8);}
#endif
}
bool WindowsServices::unmap_file_view(GuestMemory& memory,std::uint64_t address,bool dib,std::uint32_t flags){
#if defined(_WIN32)
    (void)memory;(void)address;(void)dib;(void)flags;last_error_=50;return false;
#else
    if(flags&~3U){last_error_=87;return false;}
    if(!mappings_){last_error_=487;return false;}const auto view=mappings_->views.find(address);
    if(view==mappings_->views.end() || view->second.dib!=dib){last_error_=487;return false;}
    if((flags&2U) && !view->second.placeholder){last_error_=87;return false;}
    if(flags&1U){
        // 映射仍存在時向宿主提出短期重用提示；此提示不改變內容或持久化語義。
        auto& window=*view->second.object->window;(void)::madvise(window.data,static_cast<std::size_t>(window.size),MADV_WILLNEED);
    }
    memory.discard(GuestAddress{address},static_cast<std::size_t>(view->second.size));
    if(view->second.object->image){memory.release_virtual_range(GuestAddress{address},view->second.size);runtime_.virtual_regions.erase(address);}
    if(view->second.placeholder){
        if(flags&2U)runtime_.virtual_regions.at(address)=VirtualRegion{view->second.size,1,true,false};
        else {memory.release_virtual_range(GuestAddress{address},view->second.size);runtime_.virtual_regions.erase(address);}
    }
    runtime_.virtual_page_protections.erase(runtime_.virtual_page_protections.lower_bound(address),runtime_.virtual_page_protections.lower_bound(address+view->second.size));mappings_->views.erase(view);return true;
#endif
}
bool WindowsServices::flush_file_view(std::uint64_t address,std::uint64_t length){
#if defined(_WIN32)
    (void)address;(void)length;last_error_=50;return false;
#else
    const auto fail=[&](std::uint32_t error){last_error_=error;return false;};
    if(!mappings_)return fail(487);
    auto view=mappings_->views.upper_bound(address);if(view==mappings_->views.begin())return fail(487);
    --view;const auto offset=address-view->first;
    if(offset>=view->second.size || (length && length>view->second.size-offset))return fail(487);
    if(view->second.copy)return true;
    if(::msync(view->second.object->window->data,static_cast<std::size_t>(view->second.object->window->size),MS_SYNC))return fail(os_error());
    return true;
#endif
}
std::uint64_t WindowsServices::map_dib_section(GuestMemory& memory,std::uint64_t handle,std::uint32_t offset,std::uint64_t size,std::uint64_t& view){
    view=0;
#if defined(_WIN32)
    (void)memory;(void)handle;(void)offset;(void)size;last_error_=50;return 0;
#else
    if(offset%4){last_error_=87;return 0;}if(!mappings_ || !mappings_->handles.contains(handle)){last_error_=6;return 0;}
    const auto protection=mappings_->handles.at(handle).object->protection;if(protection!=4 && protection!=8){last_error_=87;return 0;}
    const auto base=static_cast<std::uint64_t>(offset)&~(granularity-1),delta=offset-base;
    view=map_file_view(memory,handle,protection==8?1U:2U,base,delta+size,0,true);return view?view+delta:0;
#endif
}
std::span<const WindowsServiceDescriptor> mapping_service_descriptors() {
    static constexpr WindowsServiceDescriptor table[]{
        {"dcomp.dll","DCompositionCreateSurfaceHandle",3},
        {"psapi.dll","GetMappedFileNameA",4},{"psapi.dll","GetMappedFileNameW",4},{"kernel32.dll","K32GetMappedFileNameA",4},{"kernel32.dll","K32GetMappedFileNameW",4},{"ntdll.dll","NtQuerySection",5},{"kernel32.dll","CreateFileMappingW",6},{"kernel32.dll","CreateFileMappingA",6},{"kernel32.dll","CreateFileMappingNumaW",7},{"kernel32.dll","CreateFileMappingFromApp",5,1U<<3},
        {"kernel32.dll","OpenFileMappingW",3},{"kernel32.dll","OpenFileMappingA",3},
        {"kernel32.dll","MapViewOfFile",5},{"kernel32.dll","MapViewOfFileEx",6},{"kernel32.dll","MapViewOfFileExNuma",7},{"kernel32.dll","MapViewOfFileFromApp",4,1U<<2},
        {"kernel32.dll","UnmapViewOfFile",1},{"kernel32.dll","FlushViewOfFile",2}
    };return table;
}
std::uint32_t WindowsServices::native_section_access(std::uint64_t handle,std::uint32_t access){
#if defined(_WIN32)
    (void)handle;(void)access;return 0xc00000bbU;
#else
    if(!mappings_)return 0xc0000008U;const auto found=mappings_->handles.find(handle);if(found==mappings_->handles.end())return 0xc0000008U;
    if(access&~found->second.access)return 0xc0000022U;found->second.access=access;return 0;
#endif
}
std::optional<std::uint32_t> WindowsServices::invoke_nt_section(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const WindowsCall arg(state,memory,service);const auto saved=last_error_;
    const auto finish=[&](std::uint32_t status){threads_.items.at(threads_.current).last_native_status=status;last_error_=saved;arg.return_to(state,status);return std::optional<std::uint32_t>{};};
#if defined(_WIN32)
    return finish(0xc00000bbU);
#else
    try{
        if(service.symbol=="NtQuerySection" || service.symbol=="NtExtendSection"){
            if(!mappings_ || !mappings_->handles.contains(arg(0)))return finish(object_type(arg(0)).empty()?0xc0000008U:0xc0000024U);
            const auto& handle=mappings_->handles.at(arg(0));const bool extend=service.symbol=="NtExtendSection";
            if(handle.object->fence || handle.object->composition_luid || handle.object->graphics_share || handle.object->kmt_bundle())return finish(0xc0000024U);
            if(!(handle.access&(extend?16U:1U)))return finish(0xc0000022U);
            auto& object=*handle.object;
            if(!extend){
                if(arg(1)>1)return finish(0xc0000003U);
                if(arg(1)==1 && !object.image)return finish(0xc0000049U);
                const auto size=arg(1)==1?(x86_?48U:64U):(x86_?16U:24U);
                if(arg(4))memory.store(GuestAddress{arg(4)},x86_?32:64,size);
                if(arg(3)<size)return finish(0xc0000004U);
                memory.check(GuestAddress{arg(2)},size,Access::Write);
                if(const auto error=refresh_mapping_size(object))return finish(error==8?0xc0000017U:0xc0000185U);
                if(arg(1)==1){memory.write(GuestAddress{arg(2)},image_section_information(*object.image,x86_));return finish(0);}
                memory.write(GuestAddress{arg(2)},std::vector<std::uint8_t>(size));
                memory.store(GuestAddress{arg(2)+(x86_?4:8)},32,object.image?((object.protection&~0xffU)|0x800000U):object.file_descriptor>=0?0x8800000U:0x8000000U);
                memory.store(GuestAddress{arg(2)+(x86_?8:16)},64,object.size);return finish(0);
            }
            memory.check(GuestAddress{arg(1)},8,Access::Write);const auto requested=memory.load(GuestAddress{arg(1)},64);
            if(!requested || requested>INT64_MAX)return finish(0xc000000dU);
            if(object.image)return finish(0xc0000087U);
            if(requested>maximum_memory_limit)return finish(0xc0000040U);
            if(object.file_descriptor<0)return finish(0xc00000f1U);
            DirectoryLock lock(object.name_space->directory);Header header{};
            if(::pread(object.descriptor,&header,sizeof(header),0)!=sizeof(header) || header.signature!=magic)return finish(0xc0000185U);
            const auto size=(requested+4095)&~UINT64_C(4095);
            if(size>header.size){
                struct stat info{};if(::fstat(object.file_descriptor,&info))return finish(0xc0000185U);
                auto window=std::make_shared<MappingWindow>(size,mapping_window_flags(object),object.file_descriptor,0);
                if(window->data==MAP_FAILED)return finish(0xc0000017U);
                if(static_cast<std::uint64_t>(info.st_size)<size && ::ftruncate(object.file_descriptor,static_cast<off_t>(size)))return finish(0xc00000f1U);
                // 中繼資料發布受既有跨程序鎖保護；舊 view 不擴大、不換址。
                if(::ftruncate(object.descriptor,static_cast<off_t>(data_offset+size)))return finish(0xc00000f1U);
                header.size=size;if(::pwrite(object.descriptor,&header,sizeof(header),0)!=sizeof(header))return finish(0xc0000185U);
                object.window=std::move(window);object.size=size;object.backing.reset();
            }else if(const auto error=refresh_mapping_window(object,header))return finish(error==8?0xc0000017U:0xc0000185U);
            memory.store(GuestAddress{arg(1)},64,object.size);return finish(0);
        }
        if(service.symbol=="NtFlushVirtualMemory"){
            if(!current_process_handle(arg(0),8U))return finish(current_process_handle(arg(0))?0xc0000022U:process_object_type(arg(0))==u"Process"?0xc00000bbU:0xc0000008U);
            const auto unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
            memory.check(GuestAddress{arg(1)},unit,Access::Write);memory.check(GuestAddress{arg(2)},unit,Access::Write);
            if(arg(3))memory.check(GuestAddress{arg(3)},unit*2,Access::Write);
            const auto address=memory.load(GuestAddress{arg(1)},bits),length=memory.load(GuestAddress{arg(2)},bits);
            const auto view=mapping_view_info(address);std::uint32_t status=0;
            if(!view || (length && length>view->size-(address-view->base)))status=0xc0000019U;
            else if(!flush_file_view(address,length))status=last_error_==8?0xc0000017U:last_error_==5?0xc0000022U:last_error_==1117?0xc0000185U:0xc000000dU;
            else{
                const auto begin=address&~UINT64_C(4095),count=length?length:view->size-(address-view->base);
                memory.store(GuestAddress{arg(1)},bits,begin);memory.store(GuestAddress{arg(2)},bits,(address-begin+count+4095)&~UINT64_C(4095));
            }
            if(arg(3)){memory.store(GuestAddress{arg(3)},bits,status);memory.store(GuestAddress{arg(3)+unit},bits,0);}
            return finish(status);
        }
        if(!current_process_handle(arg(1),8U))return finish(current_process_handle(arg(1))?0xc0000022U:process_object_type(arg(1))==u"Process"?0xc00000bbU:0xc0000008U);
        if(!mappings_)return finish(0xc0000008U);const auto found=mappings_->handles.find(arg(0));if(found==mappings_->handles.end())return finish(0xc0000008U);
        if(found->second.object->composition_luid || found->second.object->graphics_share || found->second.object->kmt_bundle())return finish(0xc0000024U);
        const bool extended=service.symbol=="NtMapViewOfSectionEx";const auto allocation=static_cast<std::uint32_t>(arg(extended?5:8));
        if(!extended && (arg(3) || (arg(7)!=1 && arg(7)!=2)))return finish(0xc00000bbU);
        if(allocation && allocation!=0x4000U)return finish((allocation&~0x20006000U)?0xc000000dU:0xc00000bbU);
        const bool replace=allocation==0x4000U;
        const auto unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        const auto size_pointer=arg(extended?4:6),offset_pointer=arg(extended?3:5);
        memory.check(GuestAddress{arg(2)},unit,Access::Write);memory.check(GuestAddress{size_pointer},unit,Access::Write);
        if(offset_pointer)memory.check(GuestAddress{offset_pointer},8,extended?Access::Read:Access::Write);
        const auto base=memory.load(GuestAddress{arg(2)},bits),length=memory.load(GuestAddress{size_pointer},bits),offset=offset_pointer?memory.load(GuestAddress{offset_pointer},64):0;
        const bool image=found->second.object->image.has_value();
        const auto protection=static_cast<std::uint32_t>(arg(extended?6:9));const auto mode=protection&0xffU;const bool copy=mode==8 || mode==0x80U,execute=mode==0x10U || mode==0x20U || mode==0x40U || mode==0x80U;
        if(mode!=2 && mode!=4 && mode!=8 && mode!=0x20U && mode!=0x40U && mode!=0x80U && !(image && (mode==1 || mode==0x10U)))return finish(0xc0000045U);
        if(image && (found->second.object->protection&0x10000000U) && mode!=2)return finish(0xc0000045U);
        if(const auto error=refresh_mapping_size(*found->second.object))return finish(error==8?0xc0000017U:0xc0000185U);
        const auto alignment=replace?UINT64_C(4096):granularity;
        if(protection!=mode || offset>INT64_MAX || offset%alignment || base%alignment || offset>=found->second.object->size || length>found->second.object->size-offset || (replace && (!base || !length || (length&4095U))))return finish(0xc000000dU);
        if(image && (offset || replace))return finish(0xc00000bbU);
        const auto size=image?found->second.object->size:length?(length+4095)&~UINT64_C(4095):found->second.object->size-offset;if(!extended && arg(4)>size)return finish(0xc000000dU);
        VirtualAddressRequirements requirements;const VirtualAddressRequirements* constraints=nullptr;
        if(extended){
            const auto array=arg(7);const auto count=static_cast<std::uint32_t>(arg(8));if(count>32 || (count && !array))return finish(0xc000000dU);
            if(count)memory.check(GuestAddress{array},static_cast<std::size_t>(count)*16,Access::Read);std::uint64_t used=0;
            for(unsigned i=0;i<count;++i){
                const auto type=memory.load(GuestAddress{array+i*16},64),value=memory.load(GuestAddress{array+i*16+8},64);
                if(!type || type>6 || (used&(UINT64_C(1)<<type)))return finish(0xc000000dU);used|=UINT64_C(1)<<type;
                if(type==1){
                    if(!value || (x86_ && value>UINT32_MAX))return finish(0xc000000dU);memory.check(GuestAddress{value},unit*3,Access::Read);
                    requirements={memory.load(GuestAddress{value},bits),memory.load(GuestAddress{value+unit},bits),memory.load(GuestAddress{value+2*unit},bits)};constraints=&requirements;
                }else if(type==2){if(value)return finish(0xc000000dU);}
                else return finish(0xc00000bbU);
            }
        }
        const auto access=(mode==4 || mode==0x40U?2U:4U)|(execute?0x20U:0U);const auto view=map_file_view(memory,arg(0),access,offset,size,base,false,copy,replace,constraints);
        if(!view)return finish(last_error_==5?0xc0000022U:last_error_==8?0xc0000017U:last_error_==487?0xc0000018U:last_error_==6?0xc0000008U:last_error_==50?0xc00000bbU:0xc000000dU);
        memory.store(GuestAddress{arg(2)},bits,view);memory.store(GuestAddress{size_pointer},bits,size);if(!extended && offset_pointer)memory.store(GuestAddress{offset_pointer},64,offset);
        return finish(image && view!=found->second.object->image->preferred_base?0x40000003U:0);
    }catch(const MemoryFault&){return finish(0xc0000005U);}catch(const std::bad_alloc&){return finish(0xc0000017U);}
#endif
}
std::uint32_t WindowsServices::kmt_bundle_section(const kmt_bundle::Attributes& attr,std::uint32_t desired,bool bundle,
                                                std::span<const std::uint8_t> bytes,std::uint64_t& handle,
                                                std::span<const std::shared_ptr<const KmtNativeFence>> fences){
#if !defined(_WIN32)
    if(!runtime_.network.external_io)return 0xc00000bbU;
    const bool create=!bytes.empty();
    if((!create && (!bundle || attr.name.empty())) || bytes.size()>kmt_bundle::maximum_bytes ||
       fences.size()>kmt_bundle::maximum_members || (!fences.empty() && (!bundle || !create)))return 0xc000000dU;
    try{
        (void)mapping_session();
        if(mappings_->handles.size()>=4096)return 0xc0000017U;
        // 一般 KMT 成員是初始化後唯讀的描述，不能經客體 view 改寫資源識別。
        const auto protection=bundle?kmt_bundle::storage_type|4U:2U;
        KmtMappingOptions kmt;
        for(std::size_t i=0;i<fences.size();++i){
            if(!fences[i])continue;
            const auto section=std::static_pointer_cast<Mapping>(fences[i]->section);
            if(!section || !section->fence_anchor || section->name_space!=mappings_->name_space)return 0xc0000008U;
            kmt.bundle[i]=section->fence_anchor;
        }
        // 區段內容與型別在具名物件鎖內一併發布，開啟者只會讀到完整的封裝。
        auto opened=open_mapping(mappings_->name_space,attr.name,bytes.size(),protection,create,attr.security,nullptr,
                                 GuestMemory::capacity_limit,bytes,false,kmt);
        if(!opened.mapping){
            switch(opened.error){
            case 2:return 0xc0000034U;
            case 5:return 0xc0000022U;
            case 8:return 0xc0000017U;
            case 123:return 0xc0000033U;
            default:return 0xc000000dU;
            }
        }
        auto& object=*opened.mapping;
        if(object.kmt_bundle()!=bundle || object.image || object.fence || object.composition_luid)return 0xc0000024U;
        if(create && opened.existed && (bundle || object.size<bytes.size() ||
           std::memcmp(object.window->data,bytes.data(),bytes.size())))return 0xc0000035U;
        // 一般 DXGK 共享 NT handle 沿用區段權限映射。成員循封裝時保存的 DACL 逐一授權。
        const auto descriptor=opened.existed?shared_object_security(object.descriptor):attr.security;
        const auto granted=object_security_access(descriptor,desired,kmt_bundle::access);
        const auto id=runtime_.allocate_wait_handle();
        mappings_->handles.emplace(id,FileMappingState::Handle{std::move(opened.mapping),granted});
        try{if(attr.inherit)runtime_.handle_flags.emplace(id,1U);}
        catch(...){mappings_->handles.erase(id);throw;}
        handle=id;
        return 0;
    }catch(const SecurityDescriptorError& error){return error.code==5?0xc0000022U:0xc0000079U;}
#else
    (void)attr;(void)desired;(void)bundle;(void)bytes;(void)handle;(void)fences;return 0xc00000bbU;
#endif
}

std::uint32_t WindowsServices::extract_kmt_bundle_fence(std::uint64_t bundle,unsigned index,const kmt_bundle::Attributes& attr,
                                                       std::uint32_t desired,std::uint32_t limit,std::uint64_t& handle){
#if !defined(_WIN32)
    using Fence=KmtNativeFence;
    if(!mapping_handle(bundle))return 0xc0000008U;
    const auto& entry=mappings_->handles.at(bundle);
    if(!entry.object->kmt_bundle() || index>=entry.object->bundle_fences.size())return 0xc0000024U;
    if(!(entry.access&4U))return 0xc0000022U;
    const auto anchor=entry.object->bundle_fences[index];
    if(!anchor || !attr.name.empty() || (limit&~3U))return 0xc000000dU;
    std::uint32_t granted;
    try{
        granted=object_security_access(attr.security,desired,{Fence::read_right|Fence::wait,Fence::read_right|Fence::signal,
                                                              Fence::read_right,Fence::all_rights});
    }catch(const SecurityDescriptorError& error){return error.code==5?0xc0000022U:0xc000000dU;}
    if(!(granted&Fence::read_right))return 0xc000000dU;
    if((granted&3U)&~limit)return 0xc0000022U;
    auto opened=open_mapping(entry.object->name_space,u"",0,0,false,{},nullptr,GuestMemory::capacity_limit,{},false,{.fence=anchor});
    if(!opened.mapping)return opened.error==8?0xc0000017U:0xc0000008U;
    NativeFenceRecord record{};
    constexpr auto shared=Fence::shared|Fence::nt_security;
    constexpr auto flags=shared|Fence::no_signal|Fence::no_wait|Fence::no_gpu_access;
    if(opened.mapping->size!=fence_page_size() || opened.mapping->protection!=4 ||
       ::pread(opened.mapping->descriptor,&record,sizeof(record),native_fence_record_offset)!=sizeof(record) ||
       record.signature!=NativeFenceRecord::magic || record.reserved || (record.flags&~flags) || (record.flags&shared)!=shared)
        return 0xc0000008U;
    if((granted&3U)&~kmt_native_access(record.flags))return 0xc0000022U;
    opened.mapping->fence=record;
    return kmt_fence_handle(opened.mapping,attr.inherit,granted,handle);
#else
    (void)bundle;(void)index;(void)attr;(void)desired;(void)limit;(void)handle;return 0xc00000bbU;
#endif
}

std::uint32_t WindowsServices::read_kmt_bundle(std::uint64_t handle,std::vector<std::uint8_t>& bytes)const{
#if !defined(_WIN32)
    if(!mapping_handle(handle))return 0xc0000008U;
    const auto& entry=mappings_->handles.at(handle);
    if(!entry.object->kmt_bundle())return 0xc0000024U;
    if(!(entry.access&4U))return 0xc0000022U;
    if(entry.object->size>kmt_bundle::maximum_bytes)return 0xc000000dU;
    const auto data=static_cast<const std::uint8_t*>(entry.object->window->data);
    bytes.assign(data,data+entry.object->size);
    return 0;
#else
    (void)handle;(void)bytes;return 0xc00000bbU;
#endif
}

// ID3D12Device::CreateSharedHandle／OpenSharedHandleByName：建立參照同一圖形物件的控制代碼，沿用映射物件的關閉、複製、繼承與安全描述元流程。
std::uint32_t WindowsServices::create_graphics_share(GuestMemory& memory,std::uint64_t attributes,std::shared_ptr<void> share,bool sync,std::uint64_t output){
#if !defined(_WIN32)
    const auto from_win32=[](std::uint32_t error){return 0x80070000U|(error&0xffffU);};
    try{
        memory.check(GuestAddress{output},8,Access::Write);
        const auto security=synchronization_descriptor(memory,attributes);
        (void)mapping_session();
        if(mappings_->handles.size()>=4096)return from_win32(8);
        auto opened=open_mapping(mappings_->name_space,u"",composition_reserved_size,4,true,security.bytes);
        if(!opened.mapping)return from_win32(opened.error);
        opened.mapping->graphics_share=std::move(share);opened.mapping->graphics_sync=sync;
        opened.mapping->window.reset();
        const auto handle=runtime_.allocate_wait_handle();
        mappings_->handles.emplace(handle,FileMappingState::Handle{std::move(opened.mapping),0x1f0003U});
        if(security.inherit)runtime_.handle_flags.emplace(handle,1U);
        memory.store(GuestAddress{output},64,handle);
        return 0;
    }catch(const SecurityDescriptorError& error){return from_win32(error.code);}
    catch(const MemoryFault&){return from_win32(998);}
    catch(const std::bad_alloc&){return from_win32(8);}
#else
    (void)memory;(void)attributes;(void)share;(void)sync;(void)output;return 0x80004001U;
#endif
}
std::shared_ptr<void> WindowsServices::graphics_share(std::uint64_t handle)const{
#if !defined(_WIN32)
    if(mappings_)if(const auto found=mappings_->handles.find(handle);found!=mappings_->handles.end())return found->second.object->graphics_share;
#else
    (void)handle;
#endif
    return {};
}

std::uint32_t WindowsServices::create_composition_surface(GuestMemory& memory,std::uint32_t desired,std::uint64_t attributes,std::uint64_t output){
#if !defined(_WIN32)
    constexpr auto invalid_argument=0x80070057U;
    const auto from_win32=[](std::uint32_t error){return 0x80070000U|(error&0xffffU);};
    if(!output)return invalid_argument;
    const std::uint8_t bits=x86_?32:64;
    try{
        memory.check(GuestAddress{output},bits/8,Access::Write);
        if(desired&~composition_access)return invalid_argument;
        const auto security=synchronization_descriptor(memory,attributes);
        (void)mapping_session();
        if(mappings_->handles.size()>=4096)return from_win32(8);
        auto opened=open_mapping(mappings_->name_space,u"",composition_reserved_size,4,true,security.bytes);
        if(!opened.mapping)return from_win32(opened.error);
        const auto [luid,error]=allocate_luid();
        if(error)return from_win32(error);
        CompositionRecord record;
        record.luid=luid;
        if(!section_write(opened.mapping->descriptor,composition_record_offset,
                          {reinterpret_cast<const std::uint8_t*>(&record),sizeof(record)}))return from_win32(1117);
        opened.mapping->composition_luid=luid;
        opened.mapping->window.reset();
        const auto handle=runtime_.allocate_wait_handle();
        mappings_->handles.emplace(handle,FileMappingState::Handle{std::move(opened.mapping),desired});
        try{
            if(security.inherit)runtime_.handle_flags.emplace(handle,1U);
            memory.store(GuestAddress{output},bits,handle);
        }catch(...){
            runtime_.handle_flags.erase(handle);
            mappings_->handles.erase(handle);
            throw;
        }
        return 0;
    }catch(const SecurityDescriptorError& error){return from_win32(error.code);}
    catch(const MemoryFault&){return from_win32(998);}
    catch(const std::bad_alloc&){return from_win32(8);}
#else
    (void)memory;(void)desired;(void)attributes;(void)output;return 0x80004001U;
#endif
}
std::optional<std::uint32_t> WindowsServices::invoke_mapping(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    if(!runtime_.network.external_io)throw HostCallFault("共用映射不支援 deterministic compare");
    if(service.symbol=="NtQuerySection")return invoke_nt_section(state,memory,service);
    const WindowsCall arg(state,memory,service); const auto symbol = service.symbol;
    const auto dword = [&](unsigned index) { return static_cast<std::uint32_t>(arg(index)); };
    if(symbol=="DCompositionCreateSurfaceHandle"){
        arg.return_to(state,create_composition_surface(memory,dword(0),arg(1),arg(2)));
        return std::nullopt;
    }
    std::uint64_t result = 0;
    const auto fail = [&](std::uint32_t error) { last_error_ = error; result = 0; };
#if defined(_WIN32)
    fail(50);
#else
    try{
    if(service.family!="internal-nt-mapping")if(const auto native=invoke_native_mapping(state,memory,service)){
        arg.return_to(state,*native);return std::nullopt;
    }
    (void)mapping_session();
    if(symbol.find("GetMappedFileName")!=symbol.npos){
        if(!current_process_handle(arg(0),0x400))fail(6);
        else if(!arg(2) || !dword(3))fail(87);
        else {
            const auto path=mapped_file_name(arg(1));
            if(path.empty())fail(memory.query(GuestAddress{arg(1)})?1006:487);
            else {
                const bool wide=symbol.ends_with('W');const auto ansi=utf16_to_ansi(path);const auto length=wide?path.size():ansi.size(),count=std::min<std::size_t>(length,dword(3)-1);
                if(wide)memory.write(GuestAddress{arg(2)},utf16_bytes(path.substr(0,count)));else {std::vector<std::uint8_t> bytes(ansi.begin(),ansi.begin()+static_cast<std::ptrdiff_t>(count));bytes.push_back(0);memory.write(GuestAddress{arg(2)},bytes);}
                result=std::min<std::uint64_t>(length,dword(3));if(length>=dword(3))last_error_=122;
            }
        }
    }
    else if(symbol=="DuplicateHandle"){
        const auto source=mappings_->handles.find(arg(1));const bool close_source=(dword(6)&1U)!=0;
        const bool current=current_process_handle(arg(0),0x40),protected_source=(runtime_.handle_flags[arg(1)]&2U)!=0;
        const auto close=[&]{if(close_source && current && !protected_source){mappings_->handles.erase(arg(1));runtime_.handle_flags.erase(arg(1));}};
        struct Cleanup {const decltype(close)& action;~Cleanup(){action();}} cleanup{close};
        if(source==mappings_->handles.end() || !current || (!current_process_handle(arg(2),0x40) && !(close_source && !arg(2))))fail(6);
        else if(dword(6)&~3U)fail(87);
        else if(close_source && protected_source)fail(5);
        else if(!arg(2))result=1;
        else if(!(dword(6)&2U) && (dword(4)&~source->second.access))fail(5);
        else if(mappings_->handles.size()>=4096)fail(8);
        else {
            if(arg(3))memory.check(GuestAddress{arg(3)},x86_?4:8,Access::Write);
            const auto token=runtime_.allocate_wait_handle();auto copy=source->second;if(!(dword(6)&2U))copy.access=dword(4);
            mappings_->handles.emplace(token,std::move(copy));runtime_.handle_flags[token]=arg(5)?1:0;
            if(arg(3))memory.store(GuestAddress{arg(3)},x86_?32:64,token);result=1;
        }
    }
    else if (symbol.starts_with("CreateFileMapping") || symbol.starts_with("OpenFileMapping")) {
        // CreateFileMappingNumaW 多一個偏好 NUMA 節點（單一節點，略過）；CreateFileMappingFromApp 以單一 64 位元大小取代高低兩半，名稱移到第 5 個參數。
        const bool create = symbol.starts_with("Create"),from_app=symbol=="CreateFileMappingFromApp"; const auto name_at = arg(create ? (from_app?4:5) : 2);
        // Native 建立／再次開啟保留原 DesiredAccess；不能為共用 Win32 流程多要求權限，
        // 再於完成時縮小 handle。新建與既有物件均沿相同權限值，DACL 仍照原流程檢查。
        const auto create_access=create && service.family=="internal-nt-mapping"?dword(6):0xf001fU;
        const auto security=create?synchronization_descriptor(memory,arg(1)):SynchronizationDescriptor{arg(1)!=0,{}};
        auto name = name_at ? (symbol.ends_with('W') || from_app ? read_utf16(memory,GuestAddress{name_at}) : ansi_to_utf16(read_ansi(memory,name_at))) : std::u16string{};
        // 私有命名空間別名與 BaseNamedObjects 下的子目錄（物件命名空間）轉成既有具名物件名稱。
        const auto namespace_error=name.empty()?0U:win32_namespace_object_name(name,create);
        if(name.starts_with(u"Local\\"))name.erase(0,6);
        const auto protection = create ? dword(2) : 0;
        const auto attributes=protection&~0xffU,mode=protection&0xffU;
        const bool image=(attributes&0x1000000U)!=0;
        const auto size = create ? (from_app ? arg(3) : (std::uint64_t{dword(3)} << 32) | dword(4)) : 0;
        if(namespace_error)fail(namespace_error);
        else if (create && ((attributes && attributes!=0x8000000U && attributes!=0x1000000U && attributes!=0x11000000U) ||
            (mode!=2 && mode!=4 && mode!=8 && mode!=0x20U && mode!=0x40U && mode!=0x80U) ||
            (attributes==0x11000000U && mode!=2))) fail(87);
        else if (auto existing=create && !name.empty()?open_mapping(mappings_->name_space,name,0,0,false,{}):Opened{};existing.mapping){
            if(existing.mapping->kmt_bundle())fail(6);
            else {
                // 已存在時沿用原物件；不能先擴張呼叫者此次傳入的檔案。
                DirectoryLock lock(mappings_->name_space->directory);
                const auto descriptor=shared_object_security(existing.mapping->descriptor);
                const auto granted=object_security_access(descriptor,create_access,{0x20005U,0x20012U,0x20008U,0xf001fU});
                result=runtime_.allocate_wait_handle();mappings_->handles.emplace(result,FileMappingState::Handle{std::move(existing.mapping),granted});runtime_.handle_flags[result]=security.inherit?1U:0U;last_error_=183;
            }
        }
        else if (create && arg(0) != (x86_?UINT32_MAX:UINT64_MAX)) {
            const auto file = files_.find(arg(0));
            if (file == files_.end()) fail(6);
            else if (file->second.native && file->second.native->null_device()) fail(6);
            else if (file->second.native && file->second.native->volume_device()) fail(1);
            else if (!file->second.native) fail(50);
            else if (!(file->second.access & (0x80000000U|1U|0x20U)) || (!image && (mode==4 || mode==0x40U) && !(file->second.access & (0x40000000U|2U)))) fail(5);
            else {
                auto info = file->second.native->information(); const auto bytes = image?info.metadata.size:size?size:info.metadata.size;
                if (info.error) fail(info.error);
                else if (!bytes || bytes > (image?UINT32_MAX:maximum_memory_limit)) fail(image?193:bytes?87:1006);
                else if (bytes > info.metadata.size && !(file->second.access & (0x40000000U|2U))) fail(5);
                else if (bytes > info.metadata.size && file->second.native->truncate(bytes)) fail(5);
                else {
                    mapping_detail::Fd native{file->second.native->duplicate_descriptor()};
                    if(native.value<0)fail(os_error());
                    else {
                        // 匿名與命名檔案 section 共用中繼資料及檔案 broker，擴張和繼承
                        // 不另走持有裸 fd、無法發布新大小的特例。
                        const MappingFileInput input{native.value,utf8_to_utf16(file->second.path),file->second.native->retain_file()};
                        auto opened=open_mapping(mappings_->name_space,name,bytes,protection,true,security.bytes,&input,memory.limit());
                        if(opened.error)fail(opened.error);
                        else {
                            const auto granted=opened.existed?object_security_access(shared_object_security(opened.mapping->descriptor),create_access,{0x20005U,0x20012U,0x20008U,0xf001fU}):create_access;
                            result=runtime_.allocate_wait_handle();mappings_->handles.emplace(result,FileMappingState::Handle{std::move(opened.mapping),granted});runtime_.handle_flags[result]=security.inherit?1U:0U;last_error_=opened.existed?183U:0U;
                        }
                    }
                }
            }
        }
        else if (!create && name.empty()) fail(87);
        else {
            auto opened = open_mapping(mappings_->name_space,name,size,protection,create,security.bytes);
            if (opened.error) fail(opened.error);
            else {
                const auto access = create ? create_access : dword(0);
                if(opened.mapping->kmt_bundle())fail(6);
                else if (!create && !allows(opened.mapping->protection,access)) fail(5);
                else {
                    DirectoryLock lock(mappings_->name_space->directory);const auto descriptor=shared_object_security(opened.mapping->descriptor);if(descriptor.empty())throw SecurityDescriptorError{1338};// 新建物件的初始 handle 具完整權限；DACL 保護之後的開啟。
                    const auto granted=create && !opened.existed?access:object_security_access(descriptor,access,{0x20005U,0x20012U,0x20008U,0xf001fU});
                    result = runtime_.allocate_wait_handle(); mappings_->handles.emplace(result,FileMappingState::Handle{std::move(opened.mapping),granted});runtime_.handle_flags[result]=security.inherit?1U:0U;
                    if(create) last_error_ = opened.existed ? 183 : 0;
                }
            }
        }
    } else if (symbol == "MapViewOfFileFromApp") {
        // 單一 64 位元檔案位移；不指定位址。
        result=map_file_view(memory,arg(0),dword(1),arg(2),arg(3),0);
    } else if (symbol == "MapViewOfFile" || symbol == "MapViewOfFileEx" || symbol == "MapViewOfFileExNuma") {
        result=map_file_view(memory,arg(0),dword(1),(std::uint64_t{dword(2)}<<32)|dword(3),arg(4),symbol!="MapViewOfFile"?arg(5):0);
    } else if (symbol == "UnmapViewOfFile") {
        result=unmap_file_view(memory,arg(0));
    } else if (symbol == "FlushViewOfFile") {
        result=flush_file_view(arg(0),arg(1));
    } else throw HostCallFault("未知 FileMapping 服務");
    }catch(const SecurityDescriptorError& error){fail(error.code);}catch(const MemoryFault&){fail(998);}catch(const std::bad_alloc&){fail(8);}catch(const std::invalid_argument&){fail(123);}
#endif
    arg.return_to(state,result);return std::nullopt;
}
std::uint64_t WindowsServices::map_host_memory(GuestMemory& memory,std::shared_ptr<void> owner,std::span<std::uint8_t> bytes,bool checked){
    return map_host_memory(memory,std::move(owner),bytes,read_write,checked);
}
std::uint64_t WindowsServices::map_host_memory(GuestMemory& memory,std::shared_ptr<void> owner,std::span<std::uint8_t> bytes,
                                              Permissions permissions,bool checked){
    // 與檔案檢視相同的位址搜尋：避開保留區與既有映射，以配置粒度對齊。
    const auto limit=user_address_limit();const auto size=bytes.size();
    std::uint64_t address=(runtime_.next_virtual+granularity-1)&~(granularity-1);
    for(;;){
        if(address<granularity || address>=limit || size>limit-address)return 0;
        const auto end=address+size;std::uint64_t conflict_end=0;
        const auto next=runtime_.virtual_regions.upper_bound(address);
        if(next!=runtime_.virtual_regions.begin()){const auto previous=std::prev(next);if(previous->first+previous->second.size>address)conflict_end=previous->first+previous->second.size;}
        if(next!=runtime_.virtual_regions.end() && next->first<end)conflict_end=std::max(conflict_end,next->first+next->second.size);
        auto mapped=memory.query(GuestAddress{address});if(!mapped)mapped=memory.next_mapping(GuestAddress{address});
        if(mapped && mapped->base.value<end)conflict_end=std::max(conflict_end,mapped->base.value+mapped->size);
        if(!conflict_end)break;
        address=(conflict_end+granularity-1)&~(granularity-1);
    }
    if(size>memory.remaining_capacity())return 0;
    try{
        // 生命週期由 owner 持有（撤除客體映射前不釋放），長度固定：StableShared 讓客體存取不經受檢慢速路徑。
        auto backing=std::make_shared<MemoryBacking>(std::move(owner),bytes,checked?MemoryBacking::ExternalAccess::Checked:MemoryBacking::ExternalAccess::StableShared);
        memory.map_shared(GuestAddress{address},size,permissions,backing,0);
    }catch(const std::exception&){return 0;}
    runtime_.next_virtual=(address+size+granularity-1)&~(granularity-1);
    return address;
}
namespace detail {
// 匿名宿主分頁（初始為零、宿主分頁對齊）：供 map_host_memory 映入客體，同時作為後端緩衝內容的零複製後備
// （D3D12 CPU 可見堆積、D3D11 DISCARD 免複製更名共用）。
std::shared_ptr<void> host_anonymous_pages(std::size_t size){
    void* data=mmap(nullptr,size,PROT_READ|PROT_WRITE,MAP_ANON|MAP_PRIVATE,-1,0);
    if(data==MAP_FAILED)return nullptr;
    return std::shared_ptr<void>(data,[size](void* pages){munmap(pages,size);});
}
// 組合式宿主分頁：total 位元組的虛擬範圍，segments 各段（目標位移、來源宿主分頁）與來源共用同一批實體分頁（任一邊寫入另一邊立即可見），
// 來源可以來自不同的宿主分頁塊（例如多個 D3D12 UPLOAD 堆積）；其餘範圍以同一塊零分頁反覆共用對映：讀到 0，只占一塊實體記憶體。
// 供後端以免複製緩衝承載「對映到 CPU 可見堆積的保留緩衝」（未對映的磚讀到 0）。owners 讓來源分頁活到這個範圍釋放。
// total、各段位移與長度須為 64 KiB 的倍數，各段依位移排序、互不重疊、來源宿主分頁對齊；失敗回傳 nullptr（呼叫端沿用原本的複製路徑）。
// zero_chunk：空隙反覆共用的零分頁塊大小（64 KiB 的倍數）。空隙的 VM 對映項數＝空隙長度÷塊大小；後端把整個範圍釘住給 GPU 時
// 成本隨對映項數增加（2 GiB 以 64 KiB 為塊是 3 萬多項），塊越大項數越少，代價是多占一塊實體記憶體。
// zeros：呼叫端提供的零分頁（64 KiB 的倍數、宿主分頁對齊、內容永遠為零且不釋放），許多範圍共用同一塊時不必各自占一塊；空值則自行配置。
std::shared_ptr<void> host_composed_pages(std::size_t total,std::vector<std::shared_ptr<void>> owners,
                                          std::span<const std::pair<std::size_t,std::span<std::uint8_t>>> segments,std::size_t zero_chunk,std::span<std::uint8_t> zeros){
#if defined(__APPLE__)
    constexpr std::size_t unit=65536;
    if(owners.empty() || segments.empty() || !total || (total%unit))return nullptr;
    std::size_t cursor=0;
    for(const auto& [offset,source]:segments){
        if(offset<cursor || source.empty() || (offset%unit) || (source.size()%unit) || source.size()>total-offset ||
           reinterpret_cast<std::uintptr_t>(source.data())%static_cast<std::uintptr_t>(getpagesize()))return nullptr;
        cursor=offset+source.size();
    }
    mach_vm_address_t region=0;
    if(mach_vm_allocate(mach_task_self(),&region,total,VM_FLAGS_ANYWHERE)!=KERN_SUCCESS)return nullptr;
    const auto share=[&](std::size_t target,std::size_t size,mach_vm_address_t from){
        vm_prot_t current=0,maximum=0;mach_vm_address_t at=region+target;
        return mach_vm_remap(mach_task_self(),&at,size,0,VM_FLAGS_FIXED|VM_FLAGS_OVERWRITE,mach_task_self(),from,FALSE,&current,&maximum,VM_INHERIT_NONE)==KERN_SUCCESS &&
            at==region+target && (current&(VM_PROT_READ|VM_PROT_WRITE))==(VM_PROT_READ|VM_PROT_WRITE);
    };
    bool ok=true;
    // 空隙：第一個空隙開頭的一塊維持新配置的零分頁，之後各空隙先共用這一塊，再在空隙內以已對映的範圍倍增共用。
    const auto chunk=std::max(unit,zero_chunk-zero_chunk%unit);
    mach_vm_address_t zero=0;std::size_t zero_size=0;
    if(!zeros.empty() && !(zeros.size()%unit)){zero=reinterpret_cast<mach_vm_address_t>(zeros.data());zero_size=zeros.size();}
    const auto fill=[&](std::size_t low,std::size_t high){
        if(low>=high)return;
        std::size_t filled=0;
        if(!zero){zero=region+low;zero_size=std::min(chunk,high-low);filled=zero_size;}
        else{filled=std::min(zero_size,high-low);ok=share(low,filled,zero);}
        while(ok && low+filled<high){const auto step=std::min(filled,high-low-filled);ok=share(low+filled,step,region+low);filled+=step;}
    };
    cursor=0;
    for(const auto& [offset,source]:segments){if(ok)fill(cursor,offset);cursor=offset+source.size();}
    if(ok)fill(cursor,total);
    for(const auto& [offset,source]:segments)if(ok)ok=share(offset,source.size(),reinterpret_cast<mach_vm_address_t>(source.data()));
    if(!ok){mach_vm_deallocate(mach_task_self(),region,total);return nullptr;}
    try{
        return std::shared_ptr<void>(reinterpret_cast<void*>(region),[total,owners=std::move(owners)](void* pages){
            mach_vm_deallocate(mach_task_self(),reinterpret_cast<mach_vm_address_t>(pages),total);});
    }catch(...){mach_vm_deallocate(mach_task_self(),region,total);return nullptr;}
#else
    (void)total;(void)owners;(void)segments;(void)zero_chunk;return nullptr;
#endif
}
}
}
