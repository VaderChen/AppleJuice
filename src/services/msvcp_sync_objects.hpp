#pragma once
#include "x64arm/memory.hpp"
#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string_view>

namespace x64arm {
struct Msvcp100State;
namespace msvcp_sync {
constexpr bool legacy_once_provider(std::string_view family){
    return family=="msvcp80.dll" || family=="msvcp90.dll" || family=="msvcp100.dll" ||
           family=="msvcp110.dll" || family=="msvcp120.dll";
}
constexpr bool indirect_handles(std::string_view dll){
    return dll=="msvcp110.dll" || dll=="msvcp120.dll";
}

// VC11／VC12 的公開 ABI 傳 handle 的位址。引擎先前也接受直接傳入已配置的物件。
class LegacyObjects {
public:
    void insert(std::uint64_t object){std::unique_lock lock(mutex_);objects_.insert(object);}
    void erase(std::uint64_t object){std::unique_lock lock(mutex_);objects_.erase(object);}
    std::uint64_t address(GuestMemory& memory,std::uint64_t argument,unsigned bits) const{
        if(!argument)return 0;
        std::shared_lock lock(mutex_);
        if(objects_.contains(argument))return argument;
        return memory.load(GuestAddress{argument},static_cast<std::uint8_t>(bits));
    }
private:
    mutable std::shared_mutex mutex_;
    std::set<std::uint64_t> objects_;
};
LegacyObjects& legacy_objects(Msvcp100State&);

enum class MutexBackend : std::uint32_t { Srw, CriticalSection, Concrt };

// 模式只影響之後建構的 VC14 mutex。舊物件與 modern inline 建構的物件保有自己的 primitive。
class ModeSelection {
public:
    void select(std::uint32_t mode){
        selected_.store(mode<2?MutexBackend::Srw:mode==2?MutexBackend::CriticalSection:MutexBackend::Concrt,
                        std::memory_order_relaxed);
    }
    MutexBackend selected() const {return selected_.load(std::memory_order_relaxed);}
    MutexBackend backend(std::uint64_t address) const {
        if(!has_alternates_.load(std::memory_order_acquire))return MutexBackend::Srw;
        std::shared_lock lock(mutex_);
        const auto it=backends_.find(address);
        return it==backends_.end()?MutexBackend::Srw:it->second;
    }
    void assign(std::uint64_t address,MutexBackend backend){
        if(backend==MutexBackend::Srw){
            forget(address);
            return;
        }
        std::unique_lock lock(mutex_);
        backends_.insert_or_assign(address,backend);
        has_alternates_.store(true,std::memory_order_release);
    }
    void forget(std::uint64_t address){
        if(!has_alternates_.load(std::memory_order_acquire))return;
        std::unique_lock lock(mutex_);
        backends_.erase(address);
        if(backends_.empty())has_alternates_.store(false,std::memory_order_release);
    }
private:
    std::atomic<MutexBackend> selected_{MutexBackend::Srw};
    std::atomic<bool> has_alternates_{};
    mutable std::shared_mutex mutex_;
    std::map<std::uint64_t,MutexBackend> backends_;
};
ModeSelection& modes(Msvcp100State&);

constexpr std::uint64_t mutex_primitive(std::uint64_t object,unsigned unit,MutexBackend backend){
    return object+(backend==MutexBackend::Concrt?3U:2U)*unit;
}
inline void set_concrt_owner(GuestMemory& memory,std::uint64_t object,unsigned unit,MutexBackend backend,std::uint64_t tid){
    if(backend==MutexBackend::Concrt)memory.store(GuestAddress{object+2U*unit},static_cast<std::uint8_t>(unit*8U),tid);
}

// 零或負的時間戳記要求立即嘗試。正的絕對時間即使鎖可用也必須先檢查期限。
inline bool immediate_try(GuestMemory& memory,std::uint64_t target){
    auto seconds=static_cast<std::int64_t>(memory.load(GuestAddress{target},64));
    return seconds<0 || (!seconds && static_cast<std::int32_t>(memory.load(GuestAddress{target+8},32))<=0);
}
}
}
