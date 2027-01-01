#pragma once
#include "vulkan_descriptor_ring_layout.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <span>
#include <string_view>
#include <time.h>
#include <vulkan/vulkan_core.h>
namespace x64arm::vulkan_detail {
// 描述元更新的延後套用。繪製密集的程式每幀呼叫 vkUpdateDescriptorSets 約十萬次、每次只寫一兩筆，單次進出引擎的固定成本是
// 宿主實際寫入的好幾倍；客體常式改把寫入複製到自己執行緒的佇列，宿主在內容被用到之前整批套用。
//
// 規格允許延後的範圍：描述元的內容最早在綁定時使用。所以綁定前先套用相關的描述元集；提交、銷毀、釋放、重設與其他可能用到或
// 影響內容的命令之前套用全部佇列（flush_all，分類見 deferrable）。
//
// 次序：同一個描述元集的待套用紀錄只會在一個佇列裡。客體只在描述元集與佇列的目前項目相同時自己錄製；換描述元集一律進宿主
//（select），宿主先套用其他佇列中這個描述元集的紀錄並收回它們的資格，所以跨執行緒接手更新時仍維持程式的先後。
class DescriptorRings {
public:
    static constexpr unsigned count=32,capacity=X64ARM_VULKAN_RING_CAPACITY;
    static constexpr std::size_t stride=16384,bytes=stride*count;
    static_assert(X64ARM_VULKAN_RING_RECORDS+capacity*X64ARM_VULKAN_RECORD_SIZE<=stride && !(capacity&(capacity-1)));
    static bool enabled() noexcept {
        static const bool value=[]{const char* text=std::getenv("X64ARM_VULKAN_DESCRIPTOR_RING");return (!text || std::string_view(text)!="0") && !std::getenv("X64ARM_TRACE_VULKAN");}();
        return value;
    }
    // 診斷用：X64ARM_VULKAN_DESCRIPTOR_RING=alternate 時每 4 秒（開機後的單調時間）輪流使用與停用，在同一次執行內比較兩種作法。
    static bool recording() noexcept {
        static const bool alternate=[]{const char* text=std::getenv("X64ARM_VULKAN_DESCRIPTOR_RING");return text && std::string_view(text)=="alternate";}();
        return !alternate || !(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)/4'000'000'000ULL&1);
    }
    // 不需要先套用佇列的命令：只建立或查詢物件、只錄製不讀描述元內容的狀態。其他命令一律先套用。
    static bool deferrable(std::string_view symbol) noexcept {
        if(symbol.starts_with("vkCmd"))return symbol.find("Descriptor")==std::string_view::npos && !symbol.starts_with("vkCmdExecute");
        for(const std::string_view prefix:{"vkGet","vkEnumerate","vkCreate","vkAllocate","vkBegin","vkMap","vkUnmap","vkFlush","vkInvalidate","vkBind","vkWait",
                "vkAcquire","vkResetFences","vkResetCommandBuffer","vkResetEvent","vkSetEvent"})
            if(symbol.starts_with(prefix))return true;
        return false;
    }
    bool ready() const noexcept {return host_!=nullptr;}
    // 建立裝置時（協調者）映入一次；分頁在第一次使用時才占實體記憶體。
    void attach(std::shared_ptr<void> pages,std::uint64_t guest,PFN_vkUpdateDescriptorSets update) noexcept {
        if(!pages || !guest || !update)return;
        guest_=guest;update_=update;pages_=std::move(pages);host_=static_cast<std::uint8_t*>(pages_.get());
    }
    unsigned active() const noexcept {return active_.load(std::memory_order_acquire);}
    // 客體常式把自己的佇列位址留在 R10；不是佇列位址時回傳負值。
    int index(std::uint64_t guest) const noexcept {
        if(!host_ || guest<guest_)return -1;
        const auto offset=guest-guest_;
        return offset<bytes && !(offset%stride) && offset/stride<active()?static_cast<int>(offset/stride):-1;
    }
    std::uint64_t address(unsigned ring) const noexcept {return guest_+std::uint64_t{ring}*stride;}
    // 為目前執行緒取一個佇列。用完時收回擁有者已結束（TEB 已撤除或改給新執行緒）的佇列；owned(teb, 位址) 回答是否仍被使用。
    template<class Owned> int assign(std::uint64_t teb,Owned&& owned){
        if(!host_)return -1;
        const std::lock_guard lock(assign_mutex_);
        const auto used=active();
        if(used<count){
            rings_[used].teb=teb;active_.store(used+1,std::memory_order_release);return static_cast<int>(used);
        }
        for(unsigned i=0;i<count;++i)if(!owned(rings_[i].teb,address(i))){
            const std::lock_guard guard(rings_[i].mutex);
            drain(i);forget(i,0);rings_[i].teb=teb;return static_cast<int>(i);
        }
        return -1;
    }
    // 綁定或直接更新這些描述元集之前。
    void flush(std::span<const VkDescriptorSet> sets){
        for(unsigned i=0,n=active();i<n;++i){
            if(!pending(i))continue;
            if(std::none_of(sets.begin(),sets.end(),[&](auto set){return holds(i,key(set));}))continue;
            const std::lock_guard lock(rings_[i].mutex);drain(i);
        }
    }
    void flush_all(){
        for(unsigned i=0,n=active();i<n;++i)if(pending(i)){const std::lock_guard lock(rings_[i].mutex);drain(i);}
    }
    // 裝置銷毀後 handle 可能重複使用：全部套用並收回資格。
    void reset(){
        for(unsigned i=0,n=active();i<n;++i){const std::lock_guard lock(rings_[i].mutex);drain(i);forget(i,0);rings_[i].device=VK_NULL_HANDLE;}
    }
    // 停用期間收回這個佇列的資格，讓後續更新都進宿主直接套用。
    void suspend(unsigned ring){
        if(!word64(ring,X64ARM_VULKAN_RING_CURRENT).load(std::memory_order_relaxed))return;
        const std::lock_guard lock(rings_[ring].mutex);drain(ring);forget(ring,0);
    }
    static bool recordable(const VkWriteDescriptorSet& write) noexcept {
        return write.descriptorCount==1 && static_cast<std::uint32_t>(write.descriptorType)<=VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT;
    }
    // 宿主代替客體錄製（換描述元集、佇列已滿）。只由佇列的擁有者執行緒呼叫；writes 的資訊指標已是宿主指標。
    void record(unsigned ring,VkDevice device,std::span<const VkWriteDescriptorSet> writes){
        for(const auto& write:writes){
            const auto set=key(write.dstSet);
            if(word64(ring,X64ARM_VULKAN_RING_CURRENT).load(std::memory_order_relaxed)!=set || rings_[ring].device!=device)select(ring,device,set);
            auto tail=word32(ring,X64ARM_VULKAN_RING_TAIL).load(std::memory_order_relaxed);
            if(tail-word32(ring,X64ARM_VULKAN_RING_HEAD).load(std::memory_order_relaxed)>=capacity){const std::lock_guard lock(rings_[ring].mutex);drain(ring);}
            auto* const slot=record_at(ring,tail);
            std::memcpy(slot,&write.dstSet,16);
            const auto type=static_cast<std::uint32_t>(write.descriptorType);std::memcpy(slot+X64ARM_VULKAN_RECORD_TYPE,&type,4);
            if(write.pTexelBufferView)std::memcpy(slot+X64ARM_VULKAN_RECORD_INFO,write.pTexelBufferView,sizeof(VkBufferView));
            else std::memcpy(slot+X64ARM_VULKAN_RECORD_INFO,write.pImageInfo?static_cast<const void*>(write.pImageInfo):static_cast<const void*>(write.pBufferInfo),24);
            word32(ring,X64ARM_VULKAN_RING_TAIL).store(tail+1,std::memory_order_release);
        }
    }
private:
    static_assert(offsetof(VkWriteDescriptorSet,dstSet)==16 && offsetof(VkWriteDescriptorSet,dstBinding)==24 && offsetof(VkWriteDescriptorSet,dstArrayElement)==28 &&
                  sizeof(VkDescriptorImageInfo)==24 && sizeof(VkDescriptorBufferInfo)==24);
    static constexpr unsigned set_limit=8;
    struct alignas(128) Ring {
        std::mutex mutex;
        // 可能有待套用紀錄的描述元集，永遠包含目前項目；新增與重設都在鎖內，讀取端免鎖（只需看到自己之前已同步的內容）。
        std::array<std::atomic<std::uint64_t>,set_limit> sets{};std::atomic<std::uint32_t> set_count{};
        VkDevice device{};std::uint64_t teb{};
    };
    static std::uint64_t key(VkDescriptorSet set) noexcept {return reinterpret_cast<std::uintptr_t>(set);}
    std::uint8_t* base(unsigned ring) const noexcept {return host_+std::size_t{ring}*stride;}
    std::atomic_ref<std::uint32_t> word32(unsigned ring,std::size_t offset) const noexcept {return std::atomic_ref(*reinterpret_cast<std::uint32_t*>(base(ring)+offset));}
    std::atomic_ref<std::uint64_t> word64(unsigned ring,std::size_t offset) const noexcept {return std::atomic_ref(*reinterpret_cast<std::uint64_t*>(base(ring)+offset));}
    std::uint8_t* record_at(unsigned ring,std::uint32_t position) const noexcept {
        return base(ring)+X64ARM_VULKAN_RING_RECORDS+std::size_t{position&(capacity-1)}*X64ARM_VULKAN_RECORD_SIZE;
    }
    // head 在套用完成後才前進：看到相等時，先前的紀錄都已經生效。
    bool pending(unsigned ring) const noexcept {
        return word32(ring,X64ARM_VULKAN_RING_HEAD).load(std::memory_order_acquire)!=word32(ring,X64ARM_VULKAN_RING_TAIL).load(std::memory_order_acquire);
    }
    bool holds(unsigned ring,std::uint64_t set) const noexcept {
        const auto& item=rings_[ring];const auto used=std::min<std::uint32_t>(item.set_count.load(std::memory_order_acquire),set_limit);
        for(std::uint32_t i=0;i<used;++i)if(item.sets[i].load(std::memory_order_acquire)==set)return true;
        return false;
    }
    void forget(unsigned ring,std::uint64_t current) noexcept {
        word64(ring,X64ARM_VULKAN_RING_CURRENT).store(current,std::memory_order_release);
        rings_[ring].sets[0].store(current,std::memory_order_release);rings_[ring].set_count.store(current?1:0,std::memory_order_release);
    }
    // 以下須持有該佇列的鎖。先讀尾端再套用；期間新增的紀錄留給下一次。
    void drain(unsigned ring){
        const auto tail=word32(ring,X64ARM_VULKAN_RING_TAIL).load(std::memory_order_acquire);
        auto head=word32(ring,X64ARM_VULKAN_RING_HEAD).load(std::memory_order_relaxed);
        if(tail-head<=capacity && rings_[ring].device)while(head!=tail){
            std::array<VkWriteDescriptorSet,32> writes;std::uint32_t used=0;
            for(;head!=tail && used<writes.size();++head){
                const auto* const slot=record_at(ring,head);auto& write=writes[used];
                write={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,VK_NULL_HANDLE,0,0,1,VK_DESCRIPTOR_TYPE_SAMPLER,nullptr,nullptr,nullptr};
                std::memcpy(&write.dstSet,slot,16);
                std::uint32_t type=0;std::memcpy(&type,slot+X64ARM_VULKAN_RECORD_TYPE,4);
                const auto* const info=slot+X64ARM_VULKAN_RECORD_INFO;
                write.descriptorType=static_cast<VkDescriptorType>(type);
                switch(write.descriptorType){
                    case VK_DESCRIPTOR_TYPE_SAMPLER:case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
                    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
                        write.pImageInfo=reinterpret_cast<const VkDescriptorImageInfo*>(info);break;
                    case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
                        write.pTexelBufferView=reinterpret_cast<const VkBufferView*>(info);break;
                    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
                    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
                        write.pBufferInfo=reinterpret_cast<const VkDescriptorBufferInfo*>(info);break;
                    default:continue; // 佇列在客體記憶體，內容不可信：不合法的類型略過。
                }
                ++used;
            }
            if(used)update_(rings_[ring].device,used,writes.data(),0,nullptr);
        }
        // 目前項目之後可能不經宿主繼續錄製，必須留在清單。
        forget(ring,word64(ring,X64ARM_VULKAN_RING_CURRENT).load(std::memory_order_relaxed));
        word32(ring,X64ARM_VULKAN_RING_HEAD).store(tail,std::memory_order_release);
    }
    void select(unsigned ring,VkDevice device,std::uint64_t set){
        for(unsigned i=0,n=active();i<n;++i){
            if(i==ring || !holds(i,set))continue;
            const std::lock_guard lock(rings_[i].mutex);drain(i);
            if(word64(i,X64ARM_VULKAN_RING_CURRENT).load(std::memory_order_relaxed)==set)forget(i,0);
        }
        auto& item=rings_[ring];const std::lock_guard lock(item.mutex);
        const bool known=holds(ring,set);
        if(item.device!=device || (!known && item.set_count.load(std::memory_order_relaxed)>=set_limit)){drain(ring);item.device=device;}
        if(!holds(ring,set)){
            // drain 只留下目前項目，一定還有空位。
            const auto used=item.set_count.load(std::memory_order_relaxed);
            item.sets[used].store(set,std::memory_order_release);item.set_count.store(used+1,std::memory_order_release);
        }
        word64(ring,X64ARM_VULKAN_RING_CURRENT).store(set,std::memory_order_release);
    }
    std::shared_ptr<void> pages_;std::uint8_t* host_{};std::uint64_t guest_{};PFN_vkUpdateDescriptorSets update_{};
    std::atomic<unsigned> active_{};std::mutex assign_mutex_;std::array<Ring,count> rings_{};
};
}
