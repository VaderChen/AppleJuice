#pragma once

#include "x64arm/kmt_command_context.hpp"
#include "x64arm/shared_wake.hpp"
#include "x64arm/windows_gui.hpp"
#include <array>
#include <cstdint>
#include <map>

namespace x64arm {
struct KmtNativeFence {
    static constexpr std::uint32_t type=7;
    static constexpr std::uint32_t shared=1U,nt_security=2U,no_signal=16U,no_wait=32U,no_gpu_access=128U;
    static constexpr std::uint32_t wait=1U,signal=2U;
    static constexpr std::uint32_t read_right=0x20000U,all_rights=0x1f0003U;
    static constexpr unsigned private_size=64;
    static constexpr unsigned page_size=GuestMemory::guest_page_size;

    KmtCommandContext storage;
    std::shared_ptr<void> section;
    std::shared_ptr<SharedWake> wake;
    std::uint64_t* local_monitor{};
    std::uint64_t monitor_address{};
    std::map<std::uint32_t,std::uint32_t> access;
    std::array<std::uint8_t,private_size> private_data{};
    std::uint64_t object{};
    std::uint32_t flags{};

    std::uint64_t* current_value() const {return reinterpret_cast<std::uint64_t*>(storage.memory.data());}
    std::uint64_t* monitored_value() const {
        return local_monitor?local_monitor:reinterpret_cast<std::uint64_t*>(storage.memory.data()+page_size);
    }
    std::uint64_t value() const {return std::atomic_ref(*current_value()).load(std::memory_order_acquire);}
    void signal_value(std::uint64_t value,bool rewind) const {
        std::atomic_ref current(*current_value());
        if(rewind){
            if(current.exchange(value,std::memory_order_acq_rel)!=value && wake)wake->notify();
            return;
        }
        auto old=current.load(std::memory_order_acquire);
        while(old<value){
            if(current.compare_exchange_weak(old,value,std::memory_order_acq_rel)){
                if(wake)wake->notify();
                return;
            }
        }
    }
};

inline KmtNativeFence* native_fence(const GuiState::KmtSync& sync){
    return sync.type==KmtNativeFence::type?static_cast<KmtNativeFence*>(sync.backing.get()):nullptr;
}
inline bool kmt_monitored_fence(const GuiState::KmtSync& sync){return sync.type==5 || native_fence(sync);}
inline std::uint64_t kmt_sync_value(const GuiState::KmtSync& sync){
    const auto* fence=native_fence(sync);
    return fence?fence->value():sync.value;
}
inline void kmt_signal_value(GuiState::KmtSync& sync,std::uint64_t value,bool rewind){
    if(const auto* fence=native_fence(sync))fence->signal_value(value,rewind);
    else sync.set_value(rewind?value:std::max(value,sync.value));
}
inline bool kmt_fence_access(const GuiState::KmtSync& sync,std::uint32_t handle,std::uint32_t right){
    const auto* fence=native_fence(sync);
    if(!fence)return true;
    const auto it=fence->access.find(handle);
    return it!=fence->access.end() && (it->second&right)==right;
}
inline std::uint32_t kmt_native_access(std::uint32_t flags){
    return ((flags&KmtNativeFence::no_wait)?0U:KmtNativeFence::wait)|
           ((flags&KmtNativeFence::no_signal)?0U:KmtNativeFence::signal);
}
}
