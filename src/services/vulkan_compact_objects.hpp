#pragma once

#include "compact_bytes.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <span>
#include <string_view>
#include <vector>

// 客體持有的 VkShaderModule 與 VkPipelineCache 由引擎自己保存，宿主（MoltenVK）物件只在建立管線時存在。
// 程式通常把這兩種物件留到結束，MoltenVK 則為每個模組保留 SPIR-V 全文、為快取內每個著色器保留 MSL、轉換設定與 MTLLibrary，
// 有上萬個模組的程式兩者合計可達約 1 GiB。
namespace x64arm::vulkan_detail {

// 著色器模組：保存壓縮的 SPIR-V，建立管線期間才有宿主模組，最後一個使用者離開就銷毀。
struct CompactShaderModule {
    static constexpr std::uint32_t spirv_magic=0x07230203;
    VkDevice device{};PFN_vkCreateShaderModule create{};PFN_vkDestroyShaderModule destroy{};
    VkShaderModuleCreateFlags flags{};
    detail::CompactBytes code;
    std::mutex mutex;VkShaderModule real{};unsigned users{};
    bool resident{}; // 宿主模組保留到客體銷毀：無法重建（帶擴充鏈、非 SPIR-V），或轉換結果只存在模組內（管線沒有指定快取）

    CompactShaderModule()=default;
    CompactShaderModule(const CompactShaderModule&)=delete;
    CompactShaderModule& operator=(const CompactShaderModule&)=delete;
    ~CompactShaderModule(){if(real)destroy(device,real,nullptr);}

    static bool compactable(const VkShaderModuleCreateInfo& info) noexcept {
        return !info.pNext && info.pCode && info.codeSize>=20 && info.codeSize%4==0 && info.pCode[0]==spirv_magic;
    }
    // scratch 至少要有 info.codeSize 位元組。
    void store(const VkShaderModuleCreateInfo& info,std::uint8_t* scratch){
        flags=info.flags;code.assign({reinterpret_cast<const std::uint8_t*>(info.pCode),info.codeSize},scratch);
    }
    VkResult acquire(bool keep,VkShaderModule& module){
        const std::lock_guard lock(mutex);
        if(!real){
            const auto words=std::make_unique_for_overwrite<std::uint32_t[]>(code.size()/4);
            if(!code.expand(reinterpret_cast<std::uint8_t*>(words.get())))return VK_ERROR_INITIALIZATION_FAILED;
            const VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,nullptr,flags,code.size(),words.get()};
            if(const auto result=create(device,&info,nullptr,&real);result!=VK_SUCCESS){real=VK_NULL_HANDLE;return result;}
        }
        ++users;resident|=keep;module=real;return VK_SUCCESS;
    }
    void release() noexcept {
        const std::lock_guard lock(mutex);
        if(--users==0 && !resident){destroy(device,real,nullptr);real=VK_NULL_HANDLE;}
    }
};
// 一次管線建立所用的模組：依階段順序取得宿主模組，離開範圍時全部釋放。
class CompactShaderModuleUse {
    std::vector<std::shared_ptr<CompactShaderModule>> held_;
public:
    CompactShaderModuleUse()=default;
    CompactShaderModuleUse(const CompactShaderModuleUse&)=delete;
    CompactShaderModuleUse& operator=(const CompactShaderModuleUse&)=delete;
    ~CompactShaderModuleUse(){for(const auto& module:held_)module->release();}
    // modules 與 stages 一一對應；該階段沒有指定模組（程式碼在擴充鏈內）時為空，保持原值。
    VkResult bind(std::span<VkPipelineShaderStageCreateInfo> stages,std::span<const std::shared_ptr<CompactShaderModule>> modules,bool keep){
        held_.reserve(held_.size()+modules.size());
        for(std::size_t i=0;i<stages.size();++i){
            if(!modules[i])continue;
            if(const auto result=modules[i]->acquire(keep,stages[i].module);result!=VK_SUCCESS)return result;
            held_.push_back(modules[i]);
        }
        return VK_SUCCESS;
    }
};
// 管線快取：背景建立一律使用執行緒私有的宿主快取，不讀程式快取的內容，所以這裡只保存程式看得到的狀態——資料大小隨完成的管線數成長
//（有些程式靠大小判斷預先編譯的進度）。跨次執行的編譯結果由 Metal 自己的磁碟快取保存，初始資料不需要載入。
struct CompactPipelineCache {
    static constexpr std::uint32_t signature=0x43504a41; // "AJPC"
    static constexpr std::size_t header_size=sizeof(VkPipelineCacheHeaderVersionOne)+16,record_size=32;
    VkDevice device{};PFN_vkDestroyPipelineCache destroy{};VkPipelineCacheHeaderVersionOne header{};
    std::atomic<std::uint64_t> pipelines{};
    std::mutex mutex;std::uint64_t reported{}; // 上次查詢大小時回報的數量：依該大小取資料要得到完整內容，不受期間完成的管線影響
    VkPipelineCache real{}; // 需要同步建立的管線（配置回呼、必須已編譯旗標）專用，第一次用到才建立

    CompactPipelineCache()=default;
    CompactPipelineCache(const CompactPipelineCache&)=delete;
    CompactPipelineCache& operator=(const CompactPipelineCache&)=delete;
    ~CompactPipelineCache(){if(real)destroy(device,real,nullptr);}

    VkPipelineCache host(PFN_vkCreatePipelineCache create){
        const std::lock_guard lock(mutex);
        const VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,nullptr,0,0,nullptr};
        if(!real && create(device,&info,nullptr,&real)!=VK_SUCCESS)real=VK_NULL_HANDLE;
        return real;
    }
    static std::size_t size_of(std::uint64_t count) noexcept {return header_size+static_cast<std::size_t>(count)*record_size;}
    std::size_t query(){const std::lock_guard lock(mutex);reported=pipelines.load(std::memory_order_relaxed);return size_of(reported);}
    // 寫入不超過 capacity 的完整紀錄，回傳寫入的位元組數；complete 表示沒有因空間不足而截短。
    std::vector<std::uint8_t> data(std::size_t capacity,bool& complete){
        const std::lock_guard lock(mutex);complete=false;if(capacity<header_size)return {};
        const auto available=pipelines.load(std::memory_order_relaxed);const auto fits=static_cast<std::uint64_t>((capacity-header_size)/record_size);
        const auto count=std::min(available,fits);complete=count==available || count>=reported;
        std::vector<std::uint8_t> bytes(size_of(count));std::memcpy(bytes.data(),&header,sizeof header);
        const std::uint32_t tag[2]{signature,1};std::memcpy(bytes.data()+sizeof header,tag,8);std::memcpy(bytes.data()+sizeof header+8,&count,8);
        for(std::uint64_t i=0;i<count;++i)std::memcpy(bytes.data()+size_of(i),&i,8);
        return bytes;
    }
};
// 背景執行緒建立管線時各用自己的宿主快取：MoltenVK 的管線快取在著色器轉換與 Metal 編譯期間持有整個快取的鎖，共用時一次只能編一個。
// 相近的管線常連續建立並共用著色器，所以保留一段時間；每 256 個或佇列清空時丟棄，不留住 MSL 與 MTLLibrary。
class PipelinePrivateCache {
    struct Entry {VkDevice device{};VkPipelineCache cache{};unsigned built{};};
    std::mutex mutex_;std::vector<Entry> entries_;PFN_vkDestroyPipelineCache destroy_{};
    void discard(auto&& matches){
        const std::lock_guard lock(mutex_);
        std::erase_if(entries_,[&](const Entry& entry){if(!matches(entry))return false;destroy_(entry.device,entry.cache,nullptr);return true;});
    }
public:
    PipelinePrivateCache()=default;
    PipelinePrivateCache(const PipelinePrivateCache&)=delete;
    PipelinePrivateCache& operator=(const PipelinePrivateCache&)=delete;
    ~PipelinePrivateCache(){trim(true);}
    VkPipelineCache use(PFN_vkCreatePipelineCache create,PFN_vkDestroyPipelineCache destroy,VkDevice device){
        const std::lock_guard lock(mutex_);destroy_=destroy;
        for(auto& entry:entries_)if(entry.device==device){++entry.built;return entry.cache;}
        const VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO,nullptr,0,0,nullptr};VkPipelineCache cache=VK_NULL_HANDLE;
        if(create(device,&info,nullptr,&cache)!=VK_SUCCESS)return VK_NULL_HANDLE;
        entries_.push_back({device,cache,1});return cache;
    }
    void trim(bool all){discard([&](const Entry& entry){return all || entry.built>=256;});}
    // 裝置銷毀前呼叫：這時已沒有建立中的管線。
    void forget(VkDevice device){discard([&](const Entry& entry){return entry.device==device;});}
};
// X64ARM_TRACE_VULKAN_MODULES=1：每 1,000 個模組印一次原始與保存的位元組數及壓縮時間。
inline void trace_compact_module(std::size_t raw,std::size_t stored,std::uint64_t nanoseconds){
    static std::atomic<std::uint64_t> count{},raw_total{},stored_total{},time_total{};
    const auto raw_sum=raw_total.fetch_add(raw,std::memory_order_relaxed)+raw,stored_sum=stored_total.fetch_add(stored,std::memory_order_relaxed)+stored;
    const auto time_sum=time_total.fetch_add(nanoseconds,std::memory_order_relaxed)+nanoseconds;
    if(const auto serial=count.fetch_add(1,std::memory_order_relaxed)+1;serial%1000==0)
        std::fprintf(stderr,"[vulkan] 著色器模組 count=%llu spirv_bytes=%llu stored_bytes=%llu encode_ms=%.1f\n",static_cast<unsigned long long>(serial),
            static_cast<unsigned long long>(raw_sum),static_cast<unsigned long long>(stored_sum),static_cast<double>(time_sum)/1e6);
}
}
