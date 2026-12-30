#include "shader_memory_cache.hpp"
#if defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#include <compression.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <pthread.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <bit>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

namespace x64arm::detail {
namespace {
constexpr std::uint64_t magic_value=0x3143485334365846ULL;
constexpr std::uint32_t version_value=2;
constexpr unsigned probe_limit=64;
constexpr std::uint64_t slots_offset=64;
constexpr std::uint32_t payload_limit=64U<<20;
// 區段標頭：建立者填好其餘欄位後才以 release 寫入 magic；開啟者以 acquire 讀到 magic 後才使用。
struct Header {
    std::atomic<std::uint64_t> magic;
    std::uint32_t version,slot_bits;
    std::uint64_t capacity,data_offset;
    std::atomic<std::uint64_t> used;
    std::array<std::uint8_t,16> identity;
    std::atomic<std::uint64_t> last_open; // 最後一次被同身分引擎開啟的時間（epoch 秒），替換槽位時取較舊者。
};
static_assert(sizeof(Header)<=slots_offset && std::atomic<std::uint64_t>::is_always_lock_free);
// 記錄：完整鍵、原始／存放長度（相等表示未壓縮）與存放內容的 FNV-1a；其後緊接存放內容，8 位元組對齊。
struct Record {ShaderCacheKey key;std::uint32_t raw_size,stored_size;std::uint64_t checksum;};
static_assert(sizeof(Record)%8==0);
// 內容是轉譯後的著色器原始碼與反射資料。每款遊戲數千筆、整段隨遊戲常駐，因此選壓縮率較高的 LZFSE。
// 解壓時間遠低於其後的 Metal 編譯；壓縮只在首次轉譯後執行一次。共用字典只再少一點，未採用。格式由轉譯版本（含本檔雜湊）區分，不會讀到其他編碼的區段。
constexpr auto record_codec=COMPRESSION_LZFSE;
struct Counters {std::atomic<std::uint64_t> lookups{},hits{},misses{},stores{},rejects{},corrupt{};};
Counters& counters() noexcept {static Counters value;return value;}
std::uint64_t fnv(std::span<const std::uint8_t> bytes) noexcept {
    std::uint64_t hash=1469598103934665603ULL;for(const auto value:bytes){hash^=value;hash*=1099511628211ULL;}return hash;
}
std::array<std::uint8_t,16> translation_identity() noexcept {
    std::array<std::uint8_t,16> result{};
#if defined(X64ARM_SHADER_CACHE_REVISION)
    // 相同格式、轉譯來源及相依套件可跨執行檔沿用；完整來源雜湊由建置系統維護。
    constexpr std::string_view revision=X64ARM_SHADER_CACHE_REVISION;
    std::array<unsigned char,CC_SHA256_DIGEST_LENGTH> digest{};
    CC_SHA256(revision.data(),static_cast<CC_LONG>(revision.size()),digest.data());
    std::copy_n(digest.begin(),result.size(),result.begin());return result;
#else
    // 未經正式建置系統的工具仍採保守的執行檔身分，不能誤沿用不明轉譯器的資料。
    const auto* image=reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(0));
    if(!image || image->magic!=MH_MAGIC_64)return result;
    const auto* at=reinterpret_cast<const std::uint8_t*>(image+1);
    for(std::uint32_t n=0;n<image->ncmds;++n){
        load_command command;std::memcpy(&command,at,sizeof command);
        if(command.cmd==LC_UUID && command.cmdsize>=sizeof(uuid_command)){
            uuid_command uuid;std::memcpy(&uuid,at,sizeof uuid);std::memcpy(result.data(),uuid.uuid,result.size());return result;
        }
        if(command.cmdsize<sizeof command)break;
        at+=command.cmdsize;
    }
    return result;
#endif
}
void trace() noexcept {
    static const bool enabled=std::getenv("X64ARM_SHADER_MEMORY_CACHE_TRACE")!=nullptr;
    auto& c=counters();
    if(!enabled || c.lookups.load(std::memory_order_relaxed)%256)return;
    std::fprintf(stderr,"[shader_memory_cache] pid=%d lookups=%llu hits=%llu misses=%llu stores=%llu rejects=%llu corrupt=%llu\n",static_cast<int>(::getpid()),
        static_cast<unsigned long long>(c.lookups.load()),static_cast<unsigned long long>(c.hits.load()),static_cast<unsigned long long>(c.misses.load()),
        static_cast<unsigned long long>(c.stores.load()),static_cast<unsigned long long>(c.rejects.load()),static_cast<unsigned long long>(c.corrupt.load()));
}
std::uint64_t cache_capacity() noexcept {
    const auto* text=std::getenv("X64ARM_SHADER_MEMORY_CACHE_MB");
    return std::clamp<std::uint64_t>(text?std::strtoull(text,nullptr,10):256,16,2048)<<20;
}
std::uint64_t epoch_seconds() noexcept {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}
// 名稱＝格式版本、容量、客體程式鍵（X64ARM_APPLICATION_CACHE_KEY，每個程式各自的區段）與槽號的雜湊。
std::string segment_name(std::uint32_t version,std::uint64_t capacity,std::string_view scope,std::optional<std::uint32_t> slot){
    CC_SHA256_CTX context;CC_SHA256_Init(&context);
    CC_SHA256_Update(&context,&version,sizeof version);CC_SHA256_Update(&context,&capacity,sizeof capacity);
    if(slot){CC_SHA256_Update(&context,&*slot,sizeof *slot);CC_SHA256_Update(&context,scope.data(),static_cast<CC_LONG>(scope.size()));}
    std::array<std::uint8_t,CC_SHA256_DIGEST_LENGTH> digest{};CC_SHA256_Final(digest.data(),&context);
    std::string name="/x64sh";
    for(unsigned n=0;n<10;++n){static constexpr char hex[]="0123456789abcdef";name.push_back(hex[digest[n]>>4]);name.push_back(hex[digest[n]&15]);}
    return name;
}
constexpr std::uint32_t slot_count=2;
constexpr std::string_view application_prefix="x64arm-app-";
// 全部程式共用的使用者快取目錄；confstr 在設定程式範圍後回傳其下的子目錄。
// X64ARM_SHADER_MEMORY_CACHE_SCOPES 改用指定目錄列出程式鍵，供隔離測試。
std::filesystem::path shared_cache_directory(){
    if(const auto* value=std::getenv("X64ARM_SHADER_MEMORY_CACHE_SCOPES");value && *value)return value;
    const auto size=::confstr(_CS_DARWIN_USER_CACHE_DIR,nullptr,0);if(!size)return {};
    std::vector<char> text(size);if(!::confstr(_CS_DARWIN_USER_CACHE_DIR,text.data(),text.size()))return {};
    auto root=std::filesystem::path(text.data());if(!root.has_filename())root=root.parent_path();
    return root.filename().string().starts_with(application_prefix)?root.parent_path():root;
}
// 每個程式的區段在結束後仍占用記憶體。全部程式合計只保留實體記憶體的 1/64（256 MiB～1 GiB），超過時由最久未開啟者釋放；
// 其他轉譯版本的區段一天沒有開啟就釋放。程式鍵取自宿主快取目錄的 x64arm-app-<鍵>（scope_host_caches_to_application 建立）。
// 解除名稱不影響仍在使用的程序。current 是本程序的區段，不釋放。
void trim_segments(const std::filesystem::path& directory,const std::string& current,const std::array<std::uint8_t,16>& identity,std::uint64_t capacity,const std::atomic<bool>& stop){
    if(directory.empty())return;
    std::error_code error;const auto marker=directory/"x64arm-shader-cache.trimmed";
    if(const auto last=std::filesystem::last_write_time(marker,error);!error && std::filesystem::file_time_type::clock::now()-last<std::chrono::minutes(5))return;
    struct Entry {std::string name;std::uint64_t used,last;};
    std::vector<Entry> entries;std::uint64_t total=0;const auto now=epoch_seconds();
    const auto inspect=[&](std::string_view key){
        for(std::uint32_t slot=0;slot<slot_count;++slot){
            auto name=segment_name(version_value,capacity,key,slot);const int fd=::shm_open(name.c_str(),O_RDONLY,0);if(fd<0)continue;
            void* mapped=::mmap(nullptr,sizeof(Header),PROT_READ,MAP_SHARED,fd,0);::close(fd);if(mapped==MAP_FAILED)continue;
            const auto& h=*static_cast<const Header*>(mapped);
            const bool ready=h.magic.load(std::memory_order_acquire)==magic_value;
            const auto used=std::min(h.used.load(std::memory_order_relaxed),capacity),last=h.last_open.load(std::memory_order_relaxed);
            const bool foreign=h.identity!=identity;::munmap(mapped,sizeof(Header));
            if(!ready || name==current)continue; // 建立中的區段由建立者完成。
            if(foreign && last+24*3600<now && !::shm_unlink(name.c_str()))continue;
            total+=used;entries.push_back({std::move(name),used,last});
        }
    };
    inspect({});
    for(const auto& item:std::filesystem::directory_iterator(directory,error)){
        if(stop.load(std::memory_order_relaxed))return;
        const auto name=item.path().filename().string();if(name.starts_with(application_prefix))inspect(std::string_view(name).substr(application_prefix.size()));
    }
    std::uint64_t memory=0;std::size_t size=sizeof memory;
    if(::sysctlbyname("hw.memsize",&memory,&size,nullptr,0)!=0 || size!=sizeof memory)memory=0;
    const auto limit=std::clamp<std::uint64_t>(memory/64,UINT64_C(256)<<20,UINT64_C(1)<<30);
    std::sort(entries.begin(),entries.end(),[](const auto& a,const auto& b){return a.last<b.last;});
    for(const auto& entry:entries){
        if(total<=limit || stop.load(std::memory_order_relaxed))break;
        if(!::shm_unlink(entry.name.c_str()))total-=entry.used;
    }
    std::ofstream(marker,std::ios::trunc)<<total<<'\n';
}
// 低優先權執行緒整理，不占用繪圖執行緒；程序結束時在兩個項目之間停下。
class SegmentTrimmer {
    std::atomic<bool> stop_{};std::thread thread_;
public:
    void start(std::string current,std::array<std::uint8_t,16> identity,std::uint64_t capacity){
        try{thread_=std::thread([this,current=std::move(current),identity,capacity]{
            ::pthread_set_qos_class_self_np(QOS_CLASS_UTILITY,0);
            try{trim_segments(shared_cache_directory(),current,identity,capacity,stop_);}catch(...){} // 維護失敗不影響繪圖。
        });}catch(const std::system_error&){}
    }
    ~SegmentTrimmer(){stop_.store(true,std::memory_order_relaxed);if(thread_.joinable())thread_.join();}
};
class Segment {
    std::uint8_t* base_{};std::uint64_t capacity_{},data_offset_{};std::uint32_t slot_bits_{};
    Header& header() const noexcept {return *reinterpret_cast<Header*>(base_);}
    std::atomic<std::uint64_t>* slots() const noexcept {return reinterpret_cast<std::atomic<std::uint64_t>*>(base_+slots_offset);}
    // 槽表至第一筆記錄間的對齊空間。只存槽號加一，不保存可直接解參照的位址。
    std::atomic<std::uint64_t>* hints() const noexcept {return slots()+(std::uint64_t{1}<<slot_bits_);}
    bool valid_offset(std::uint64_t offset) const noexcept {
        return offset>=data_offset_ && offset%8==0 && offset<=capacity_-sizeof(Record);
    }
    Record record(std::uint64_t offset) const noexcept {Record value;std::memcpy(&value,base_+offset,sizeof value);return value;}
public:
    bool open(){
        const auto identity=translation_identity();
        if(std::all_of(identity.begin(),identity.end(),[](auto value){return value==0;}))return false; // 無法辨識引擎身分時不共用。
        capacity_=cache_capacity();
        // 約每 4 KiB 一個索引槽（256 MiB 為 65,536 槽、512 KiB）；記錄平均遠大於 4 KiB 時負載很低。
        slot_bits_=static_cast<std::uint32_t>(std::bit_width(capacity_/4096)-1);
        data_offset_=(slots_offset+(std::uint64_t{1}<<slot_bits_)*8+4095)&~std::uint64_t{4095};
        if(slots_offset+((std::uint64_t{1}<<slot_bits_)+ShaderWarmHints{}.size())*sizeof(std::atomic<std::uint64_t>)>data_offset_)return false;
        // 每個程式保留兩個槽，引擎身分寫在標頭：同身分直接沿用；兩槽都被其他引擎占用時只替換較久未開啟的一個，
        // 因此兩個引擎交替執行（候選對照、更新前後）不會互相清空，區段數量仍有上限。
        const auto* application=std::getenv("X64ARM_APPLICATION_CACHE_KEY");const std::string_view scope=application?application:"";
        const auto name_for=[&](std::uint32_t version,std::optional<std::uint32_t> slot){return segment_name(version,capacity_,scope,slot);};
        // 版本 1 是全系統單一區段：不再使用，解除名稱後由仍映射它的舊程序保留到結束。
        {constexpr std::uint32_t legacy=1;::shm_unlink(name_for(legacy,std::nullopt).c_str());}
        const auto now=epoch_seconds;
        enum class Attach {Matched,Other,Missing,Failed};
        // 開啟既有區段：身分相符即沿用；否則回報最後開啟時間供替換判斷（未完成的區段視為最舊）。
        const auto attach=[&](const std::string& name,std::uint64_t& stamp){
            stamp=0;
            const int fd=::shm_open(name.c_str(),O_RDWR,0600);
            if(fd<0)return errno==ENOENT?Attach::Missing:Attach::Failed;
            struct stat status{};
            if(::fstat(fd,&status)!=0 || static_cast<std::uint64_t>(status.st_size)<capacity_){::close(fd);::shm_unlink(name.c_str());return Attach::Missing;}
            void* mapped=::mmap(nullptr,capacity_,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);::close(fd);
            if(mapped==MAP_FAILED)return Attach::Failed;
            base_=static_cast<std::uint8_t*>(mapped);auto& h=header();
            // 建立者在 ftruncate 與寫入 magic 之間：最多等 200 ms；逾時視為建立者已中止。
            for(unsigned wait=0;wait<200 && h.magic.load(std::memory_order_acquire)!=magic_value;++wait)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            const bool ready=h.magic.load(std::memory_order_acquire)==magic_value && h.version==version_value && h.slot_bits==slot_bits_ &&
                h.capacity==capacity_ && h.data_offset==data_offset_;
            if(ready && h.identity==identity){h.last_open.store(now(),std::memory_order_relaxed);return Attach::Matched;}
            if(ready)stamp=h.last_open.load(std::memory_order_relaxed);
            ::munmap(mapped,capacity_);base_=nullptr;return Attach::Other;
        };
        const auto create=[&](const std::string& name){
            const int fd=::shm_open(name.c_str(),O_RDWR|O_CREAT|O_EXCL,0600);
            if(fd<0)return false;
            if(::ftruncate(fd,static_cast<off_t>(capacity_))!=0){::close(fd);::shm_unlink(name.c_str());return false;}
            void* mapped=::mmap(nullptr,capacity_,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);::close(fd);
            if(mapped==MAP_FAILED){::shm_unlink(name.c_str());return false;}
            base_=static_cast<std::uint8_t*>(mapped);auto& h=header();
            h.version=version_value;h.slot_bits=slot_bits_;h.capacity=capacity_;h.data_offset=data_offset_;
            h.used.store(data_offset_,std::memory_order_relaxed);h.identity=identity;h.last_open.store(now(),std::memory_order_relaxed);
            h.magic.store(magic_value,std::memory_order_release);
            return true;
        };
        // 找到或建立本程式的區段後才整理其他程式留下的區段；每個程序一次，五分鐘內（任何程序）做過就跳過。
        const auto opened=[&](const std::string& name){static SegmentTrimmer trimmer;trimmer.start(name,identity,capacity_);return true;};
        std::array<std::string,slot_count> names;std::array<Attach,slot_count> state{};std::array<std::uint64_t,slot_count> stamps{};
        for(std::uint32_t slot=0;slot<slot_count;++slot){
            names[slot]=name_for(version_value,slot);state[slot]=attach(names[slot],stamps[slot]);
            if(state[slot]==Attach::Matched)return opened(names[slot]);
        }
        // 建立與其他程序競爭時（EEXIST）再開啟一次：同引擎的另一個程序可能剛建立完成。
        const auto create_or_join=[&](std::uint32_t slot){
            if(create(names[slot]))return true;
            std::uint64_t ignored=0;return errno==EEXIST && attach(names[slot],ignored)==Attach::Matched;
        };
        for(std::uint32_t slot=0;slot<slot_count;++slot)if(state[slot]==Attach::Missing && create_or_join(slot))return opened(names[slot]);
        if(state[0]!=Attach::Other || state[1]!=Attach::Other)return false;
        // 兩槽都屬於其他引擎：解除較久未開啟者的名稱後重建；已映射的程序保留原內容，最後一個解除映射時釋放。
        const std::uint32_t victim=stamps[0]<=stamps[1]?0:1;
        ::shm_unlink(names[victim].c_str());
        return create_or_join(victim) && opened(names[victim]);
    }
    void hint(const ShaderCacheKey& key) const noexcept {
        std::uint64_t hash;std::memcpy(&hash,key.data(),8);
        const auto mask=(std::uint64_t{1}<<slot_bits_)-1;
        for(unsigned probe=0;probe<probe_limit;++probe){
            const auto index=(hash+probe)&mask;
            const auto offset=slots()[index].load(std::memory_order_acquire);
            if(!valid_offset(offset))return;
            const auto entry=record(offset);
            if(entry.key!=key)continue;
            if(!entry.raw_size || entry.raw_size>128U*1024)return;
            constexpr auto count=ShaderWarmHints{}.size();
            const auto home=hash%count;
            // 只在首次繪製確實等候編譯時執行。先找已登記的槽號，再嘗試空位。
            // 另一程序可能同時取走提示或填入空位，最多查看一圈，不阻塞繪圖。
            static const bool probe_hints=[]{
                const auto* value=std::getenv("X64ARM_METAL_WARM_PROBE");
                return !value || std::string_view(value)!="0";
            }();
            if(probe_hints){
                for(std::size_t n=0;n<count;++n)
                    if(hints()[n].load(std::memory_order_relaxed)==index+1)return;
                for(std::size_t n=0;n<count;++n){
                    std::uint64_t expected=0;
                    if(hints()[(home+n)%count].compare_exchange_strong(expected,index+1,std::memory_order_release,
                                                                      std::memory_order_relaxed) || expected==index+1)return;
                }
            }
            // 已滿或對照模式仍替換原位置，維持固定八筆上限及原共享格式。
            hints()[home].store(index+1,std::memory_order_release);
            return;
        }
    }
    ShaderWarmHints take_hints() const noexcept {
        ShaderWarmHints result{};
        for(std::size_t i=0;i<result.size();++i){
            const auto slot=hints()[i].exchange(0,std::memory_order_acq_rel);
            if(!slot || slot>(std::uint64_t{1}<<slot_bits_))continue;
            const auto offset=slots()[slot-1].load(std::memory_order_acquire);
            if(!valid_offset(offset))continue;
            const auto entry=record(offset);
            // 取走期間若有相同提示重新發布，只準備一次。
            if(entry.raw_size && entry.raw_size<=128U*1024 &&
               std::find(result.begin(),result.begin()+i,entry.key)==result.begin()+i)result[i]=entry.key;
        }
        return result;
    }
    // 回傳已發布記錄的位置；記錄只追加且不可變，位置在程序結束前一直有效。
    std::optional<std::uint64_t> locate(const ShaderCacheKey& key) const noexcept {
        std::uint64_t hash;std::memcpy(&hash,key.data(),8);
        const auto mask=(std::uint64_t{1}<<slot_bits_)-1;
        for(unsigned probe=0;probe<probe_limit;++probe){
            const auto offset=slots()[(hash+probe)&mask].load(std::memory_order_acquire);
            if(!offset)return std::nullopt;
            if(!valid_offset(offset)){++counters().corrupt;return std::nullopt;}
            if(record(offset).key==key)return offset;
        }
        return std::nullopt;
    }
    std::optional<std::vector<std::uint8_t>> read(std::uint64_t offset) const {
        if(!valid_offset(offset)){++counters().corrupt;return std::nullopt;}
        const auto found=record(offset);
        if(found.raw_size>payload_limit || found.stored_size>found.raw_size || found.stored_size>capacity_-offset-sizeof(Record)){++counters().corrupt;return std::nullopt;}
        const std::span<const std::uint8_t> stored(base_+offset+sizeof(Record),found.stored_size);
        if(fnv(stored)!=found.checksum){++counters().corrupt;return std::nullopt;}
        std::vector<std::uint8_t> result(found.raw_size);
        if(found.stored_size==found.raw_size)std::memcpy(result.data(),stored.data(),stored.size());
        else if(compression_decode_buffer(result.data(),result.size(),stored.data(),stored.size(),nullptr,record_codec)!=result.size()){
            ++counters().corrupt;return std::nullopt;
        }
        return result;
    }
    std::optional<std::vector<std::uint8_t>> find(const ShaderCacheKey& key) const {
        const auto offset=locate(key);return offset?read(*offset):std::nullopt;
    }
    void store(const ShaderCacheKey& key,std::span<const std::uint8_t> payload) const {
        if(payload.empty() || payload.size()>payload_limit){++counters().rejects;return;}
        // 壓不小（或壓縮失敗）就存原始內容；以存放長度等於原始長度表示。
        std::vector<std::uint8_t> compressed(payload.size());
        auto stored_size=compression_encode_buffer(compressed.data(),compressed.size(),payload.data(),payload.size(),nullptr,record_codec);
        const bool raw=!stored_size || stored_size>=payload.size();
        const std::span<const std::uint8_t> stored=raw?payload:std::span<const std::uint8_t>(compressed.data(),stored_size);
        const auto need=(sizeof(Record)+stored.size()+7)&~std::size_t{7};
        auto& h=header();
        if(need>capacity_-data_offset_ || h.used.load(std::memory_order_relaxed)>capacity_-need){++counters().rejects;return;}
        const auto offset=h.used.fetch_add(need,std::memory_order_relaxed);
        if(offset>capacity_-need){++counters().rejects;return;}
        const Record value{key,static_cast<std::uint32_t>(payload.size()),static_cast<std::uint32_t>(stored.size()),fnv(stored)};
        std::memcpy(base_+offset,&value,sizeof value);std::memcpy(base_+offset+sizeof value,stored.data(),stored.size());
        // 內容完整寫入後才以 release 發布索引；同一鍵已有記錄（其他程序同時翻譯）時保留先發布者。
        std::uint64_t hash;std::memcpy(&hash,key.data(),8);
        const auto mask=(std::uint64_t{1}<<slot_bits_)-1;
        for(unsigned probe=0;probe<probe_limit;++probe){
            auto& slot=slots()[(hash+probe)&mask];std::uint64_t expected=0;
            if(slot.compare_exchange_strong(expected,offset,std::memory_order_release,std::memory_order_acquire)){++counters().stores;return;}
            if(valid_offset(expected) && record(expected).key==key)return;
        }
        ++counters().rejects;
    }
};
const Segment* segment() noexcept {
    static const Segment* value=[]()->const Segment* {
        try{auto* created=new Segment;if(created->open())return created;delete created;}catch(...){}
        return nullptr;
    }();
    return value;
}
}
bool shader_memory_cache_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_SHADER_MEMORY_CACHE");return !value || std::string_view(value)!="0";}();
    return enabled;
}
ShaderCacheKey shader_cache_key(std::uint32_t stage,std::span<const std::uint8_t> bytecode,std::span<const std::byte> variant) noexcept {
    CC_SHA256_CTX context;CC_SHA256_Init(&context);
    // 一般階段的鍵維持原格式。變體使用獨立的階段範圍和明確長度，不合併配置原始程式及描述。
    if(!variant.empty())stage|=0x80000000U;
    CC_SHA256_Update(&context,&stage,sizeof stage);
    const auto update=[&](std::span<const std::byte> block){
        while(!block.empty()){
            const auto n=std::min<std::size_t>(block.size(),UINT32_MAX);
            CC_SHA256_Update(&context,block.data(),static_cast<CC_LONG>(n));
            block=block.subspan(n);
        }
    };
    if(!variant.empty()){
        const std::uint64_t length=variant.size();
        CC_SHA256_Update(&context,&length,sizeof length);
        update(variant);
    }
    update(std::as_bytes(bytecode));
    ShaderCacheKey key{};CC_SHA256_Final(key.data(),&context);
    return key;
}
std::optional<std::vector<std::uint8_t>> shader_memory_cache_find(const ShaderCacheKey& key) {
    const auto* cache=segment();if(!cache)return std::nullopt;
    ++counters().lookups;
    auto result=cache->find(key);
    if(result)++counters().hits;else ++counters().misses;
    trace();
    return result;
}
bool shader_memory_cache_contains(const ShaderCacheKey& key) noexcept {
    const auto* cache=segment();return cache && cache->locate(key);
}
void shader_memory_cache_store(const ShaderCacheKey& key,std::span<const std::uint8_t> payload) noexcept {
    const auto* cache=segment();if(!cache)return;
    try{cache->store(key,payload);}catch(...){++counters().rejects;}
}
SharedShaderText shader_memory_cache_share(const ShaderCacheKey& key,std::string_view text) noexcept {
    const auto* cache=segment();if(!cache || text.empty() || text.size()>payload_limit)return {};
    try{
        const auto offset=cache->locate(key);if(!offset)return {};
        const auto bytes=cache->read(*offset);if(!bytes)return {};
        const std::string_view payload(reinterpret_cast<const char*>(bytes->data()),bytes->size());
        const auto at=payload.find(text);if(at==std::string_view::npos)return {};
        return {*offset,static_cast<std::uint32_t>(at),static_cast<std::uint32_t>(text.size())};
    }catch(...){return {};} // 記憶體不足時由呼叫端保存自己的副本。
}
std::string shader_memory_cache_text(const SharedShaderText& text){
    // X64ARM_TRACE_METAL_SHADER_STORAGE=1 列出每次讀回的時間、大小與耗時，核對原文只在建立管線變體時讀取。
    static const bool trace=std::getenv("X64ARM_TRACE_METAL_SHADER_STORAGE")!=nullptr;
    const auto start=trace?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
    if(const auto* cache=segment();cache && text)
        if(const auto bytes=cache->read(text.record);bytes && text.offset<=bytes->size() && text.size<=bytes->size()-text.offset){
            if(trace)std::fprintf(stderr,"[metal-shader-read] unix=%.3f bytes=%u us=%.1f\n",
                std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(),text.size,
                std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count());
            return {reinterpret_cast<const char*>(bytes->data())+text.offset,text.size};
        }
    throw std::runtime_error("著色器共享記錄無法讀回");
}
void shader_memory_cache_hint(const ShaderCacheKey& key) noexcept {
    if(const auto* cache=segment())cache->hint(key);
}
ShaderWarmHints shader_memory_cache_take_hints() noexcept {
    if(const auto* cache=segment())return cache->take_hints();
    return {};
}
}
#else
namespace x64arm::detail {
// 其他平台沒有共享記憶體快取：一律未命中，翻譯照常進行。
bool shader_memory_cache_enabled() noexcept {return false;}
ShaderCacheKey shader_cache_key(std::uint32_t,std::span<const std::uint8_t>,std::span<const std::byte>) noexcept {return {};}
std::optional<std::vector<std::uint8_t>> shader_memory_cache_find(const ShaderCacheKey&) {return std::nullopt;}
bool shader_memory_cache_contains(const ShaderCacheKey&) noexcept {return false;}
void shader_memory_cache_store(const ShaderCacheKey&,std::span<const std::uint8_t>) noexcept {}
SharedShaderText shader_memory_cache_share(const ShaderCacheKey&,std::string_view) noexcept {return {};}
std::string shader_memory_cache_text(const SharedShaderText&){return {};}
void shader_memory_cache_hint(const ShaderCacheKey&) noexcept {}
ShaderWarmHints shader_memory_cache_take_hints() noexcept {return {};}
}
#endif
