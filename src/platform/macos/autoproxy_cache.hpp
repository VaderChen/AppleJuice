#pragma once
#include "x64arm/autoproxy.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <optional>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace x64arm::autoproxy {
using Clock=std::chrono::steady_clock;
using CacheKey=std::array<std::uint8_t,32>;
enum class CacheKind : std::uint32_t { Discovery, DiscoveredScript, HttpScript };

class Cache {
    static constexpr std::uint64_t signature=0x3145484341435041ULL;
    static constexpr std::size_t capacity=256*1024;
    struct Entry {
        std::uint64_t process,session,expires;
        CacheKey network,key;
        CacheKind kind;
        std::uint32_t size;
        std::array<char,capacity> data;
    };
    struct Layout {
        std::uint64_t magic,revision,discard_revision,last_reset;
        std::array<Entry,12> entries;
    };
    struct File {
        int value{-1};
        ~File(){if(value>=0)(void)::close(value);}
    } file_;
    struct Lock {
        int file;
        explicit Lock(int fd):file(fd){
            if(file>=0)while(::flock(file,LOCK_EX)<0)if(errno!=EINTR){file=-1;break;}
        }
        ~Lock(){if(file>=0)(void)::flock(file,LOCK_UN);}
        explicit operator bool()const{return file>=0;}
    };
    Layout* layout_{};
    std::uint64_t process_{},session_{};

    static std::uint64_t ticks(Clock::time_point now){
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count());
    }
    bool matches(const Entry& entry,CacheKind kind,const CacheKey& network,const CacheKey& key)const{
        return entry.process==process_ && entry.session==session_ && entry.kind==kind &&
            entry.network==network && entry.key==key;
    }
public:
    struct Revision {std::uint64_t cache{},discard{};};
    explicit Cache(const AutoProxyCacheScope& scope,bool create=true):process_(scope.process),session_(scope.session){
        if(scope.directory.empty())return;
        const File directory{::open(scope.directory.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC)};
        if(directory.value<0)return;
        file_.value=::openat(directory.value,"autoproxy-cache-v1",O_RDWR|O_NOFOLLOW|O_CLOEXEC|(create?O_CREAT:0),0600);
        const Lock lock(file_.value);if(!lock)return;
        struct stat info{};
        if(::fstat(file_.value,&info)<0 || !S_ISREG(info.st_mode) || info.st_uid!=::geteuid() ||
           info.st_nlink!=1 || (info.st_mode&077)!=0)return;
        if(!info.st_size && create){if(::ftruncate(file_.value,sizeof(Layout))<0)return;}
        else if(info.st_size!=sizeof(Layout))return;
        auto* address=::mmap(nullptr,sizeof(Layout),PROT_READ|PROT_WRITE,MAP_SHARED,file_.value,0);
        if(address==MAP_FAILED)return;
        layout_=static_cast<Layout*>(address);
        if(!layout_->magic && create)layout_->magic=signature;
        if(layout_->magic!=signature){(void)::munmap(address,sizeof(Layout));layout_=nullptr;}
    }
    ~Cache(){if(layout_)(void)::munmap(layout_,sizeof(Layout));}
    Cache(const Cache&)=delete;
    Cache& operator=(const Cache&)=delete;

    Revision revision()const{
        if(!layout_)return {};
        const Lock lock(file_.value);if(!lock)return {};
        return {layout_->revision,layout_->discard_revision};
    }
    std::optional<std::string> read(CacheKind kind,const CacheKey& network,const CacheKey& key,Revision revision,Clock::time_point now)const{
        if(!layout_)return {};
        const Lock lock(file_.value);if(!lock || layout_->revision!=revision.cache)return {};
        for(const auto& entry:layout_->entries){
            if(entry.size && entry.size<=capacity && entry.expires>ticks(now) && matches(entry,kind,network,key))
                return std::string(entry.data.data(),entry.size);
        }
        return {};
    }
    void store(CacheKind kind,const CacheKey& network,const CacheKey& key,std::string_view value,Revision revision,Clock::time_point expires){
        if(!layout_ || value.empty() || value.size()>capacity)return;
        const Lock lock(file_.value);if(!lock || layout_->revision!=revision.cache)return;
        auto slot=std::find_if(layout_->entries.begin(),layout_->entries.end(),[&](const auto& item){return item.size && matches(item,kind,network,key);});
        if(slot==layout_->entries.end())slot=std::min_element(layout_->entries.begin(),layout_->entries.end(),[](const auto& a,const auto& b){return (a.size?a.expires:0)<(b.size?b.expires:0);});
        // 終止中的寫入者不能讓未寫完的 PAC 成為可讀項目。
        std::atomic_ref size(slot->size);
        (void)size.exchange(0,std::memory_order_acq_rel);
        slot->process=process_;slot->session=session_;slot->expires=ticks(expires);
        slot->network=network;slot->key=key;slot->kind=kind;
        std::memcpy(slot->data.data(),value.data(),value.size());
        size.store(static_cast<std::uint32_t>(value.size()),std::memory_order_release);
    }
    bool reset(std::uint32_t flags,const CacheKey& network,Clock::time_point now){
        if(!layout_)return false;
        const Lock lock(file_.value);if(!lock)return false;
        const auto time=ticks(now);
        constexpr auto reset_interval=std::chrono::nanoseconds(std::chrono::seconds(30)).count();
        if(layout_->last_reset && time>=layout_->last_reset && time-layout_->last_reset<reset_interval)return true;
        const bool all=(flags&reset_all)==reset_all;
        ++layout_->revision;
        if(flags&reset_resolvers)++layout_->discard_revision;
        for(auto& item:layout_->entries){
            if(!item.size || item.process || item.session)continue;
            const bool current=item.network==network,discovery=item.kind==CacheKind::Discovery;
            const bool nonpersistent=item.kind!=CacheKind::HttpScript;
            const bool clear_wpad=!all && discovery && ((flags&reset_all_wpad) || ((flags&reset_current_wpad) && current));
            const bool clear_scripts=!all && !discovery && (flags&reset_scripts);
            const bool clear_state=nonpersistent && (((flags&(reset_state|reset_notification)) && current) || (flags&reset_resolvers));
            if((all && current) || clear_wpad || clear_scripts || clear_state)item.size=0;
        }
        layout_->last_reset=time;
        return true;
    }
    void close_session(){
        if(!layout_ || !process_ || !session_)return;
        const Lock lock(file_.value);if(!lock)return;
        for(auto& item:layout_->entries)if(item.size && item.process==process_ && item.session==session_)item.size=0;
        // 阻止先前開始的查詢把關閉的 session 寫回快取，即使尚無已完成的項目。
        ++layout_->revision;
    }
};
}
