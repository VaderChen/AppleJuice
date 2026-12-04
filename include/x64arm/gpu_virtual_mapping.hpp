#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace x64arm {
// 保留區與已送出的更新共用配置身分。解除承諾後，handle 及底層 CPU 記憶體仍可能有效。
struct GpuVaAllocation {
    explicit GpuVaAllocation(std::uint64_t value):id(value){}
    const std::uint64_t id;
    std::atomic<bool> committed{true};
};
// 配置可能尚未駐留。頁表只記錄來源與保護屬性，不持有配置或額外扣除 GPU 配額。
struct GpuVaBinding {
    std::weak_ptr<const void> storage;
    std::shared_ptr<const GpuVaAllocation> allocation;
    std::uint64_t offset{},tile{},phase{},anchor{},protection{8},driver_protection{};
    std::uint64_t allocation_id()const{return allocation?allocation->id:0;}
    bool decommitted()const{return allocation && !allocation->committed.load(std::memory_order_acquire);}
    GpuVaBinding slice(std::uint64_t from,std::uint64_t to)const{
        auto part=*this;
        if(allocation){
            if(tile)part.phase=(phase+from-anchor)%tile;
            else part.offset+=from-anchor;
        }
        part.anchor=to;
        return part;
    }
};
struct GpuVaOperation {
    enum Kind {Map,Unmap,Copy,MapProtect};
    Kind kind{};
    std::uint64_t destination{},size{},source{};
    GpuVaBinding binding;
};
struct GpuVaUpdate {
    std::vector<GpuVaOperation> operations;
    std::uint64_t destination_id{},source_id{};
};
struct GpuVaPage {
    std::shared_ptr<const void> storage;
    std::uint64_t allocation{},offset{},length{},protection{},driver_protection{};
};
std::uint32_t map_gpu_virtual_address(std::uint64_t base,std::uint64_t minimum,std::uint64_t maximum,
                                      std::uint64_t bytes,const GpuVaBinding& binding,std::uint64_t& result);
void release_gpu_virtual_mappings(std::uint64_t allocation);
GpuVaPage resolve_gpu_virtual_address(std::uint64_t address);
// 保留中的原生 GPU 位址可附掛宿主儲存；客體仍無權釋放或重新映射該位址。
bool bind_native_gpu_virtual_storage(std::uint64_t address,std::uint64_t bytes,std::weak_ptr<const void> storage);
std::uint32_t prepare_gpu_virtual_update(GpuVaUpdate& update);
std::uint32_t apply_gpu_virtual_update(const GpuVaUpdate& update);
}
