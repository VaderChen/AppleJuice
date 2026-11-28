#pragma once
#include "x64arm/memory.hpp"
#include <cstdint>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string_view>

namespace x64arm {
struct Msvcp100State;
namespace msvcp_sync {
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

// 零或負的時間戳記要求立即嘗試。正的絕對時間即使鎖可用也必須先檢查期限。
inline bool immediate_try(GuestMemory& memory,std::uint64_t target){
    auto seconds=static_cast<std::int64_t>(memory.load(GuestAddress{target},64));
    return seconds<0 || (!seconds && static_cast<std::int32_t>(memory.load(GuestAddress{target+8},32))<=0);
}
}
}
