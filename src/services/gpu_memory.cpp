#include <cstdio>
#include "x64arm/gpu_memory.hpp"
#include "gpu_virtual_address_space.hpp"
#include "x64arm/platform.hpp"
#include <algorithm>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <sstream>
#include <stdexcept>
namespace x64arm {
namespace {
constexpr std::size_t page_size=65536;
constexpr std::uint64_t base_address=0x100000000ULL;
struct Pool {
    std::mutex mutex;
    GpuMemoryStats stats{256*1024*1024,0,0,0};
    std::uint64_t reservation{};
    GpuVirtualAddressSpace addresses;
    std::map<std::uint64_t,std::size_t> free{{base_address,256*1024*1024}};
    // 只留一個合併後多出的節點，供下一筆短命資源拆分使用。
    decltype(free)::node_type spare;
};
Pool& pool(){static Pool p;return p;}
}
std::size_t gpu_memory_limit_for_system(std::uint64_t physical_bytes){
    constexpr std::uint64_t step=32*1024*1024;
    const auto maximum=std::min(physical_bytes/2,static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()));
    return static_cast<std::size_t>(maximum/step*step);
}
std::size_t host_gpu_memory_limit(){
    static const auto maximum=gpu_memory_limit_for_system(host_physical_memory());
    if(maximum<16*1024*1024)throw std::runtime_error("宿主實體記憶體不足以設定 GPU 容量");
    return maximum;
}
void configure_gpu_memory(std::size_t bytes){
    if(bytes<16*1024*1024 || bytes>host_gpu_memory_limit() || bytes%page_size)
        throw std::invalid_argument("GPU 記憶體至少為 16 MiB、不得超過宿主實體記憶體的 50%，且為 64 KiB 的倍數");
    std::map<std::uint64_t,std::size_t> replacement{{base_address,bytes}};
    auto& p=pool();std::lock_guard lock(p.mutex);
    if(p.stats.used)throw std::logic_error("GPU 記憶體使用中，無法調整容量");
    p.free.swap(replacement);p.stats={bytes,0,0,0};p.reservation=std::min<std::uint64_t>(p.reservation,bytes);
}
GpuMemoryReservation::GpuMemoryReservation()=default;
std::size_t gpu_memory_charge(std::size_t bytes){
    if(!bytes || bytes>std::numeric_limits<std::size_t>::max()-(page_size-1))throw std::bad_alloc();
    return (bytes+page_size-1)&~(page_size-1);
}
std::shared_ptr<GpuMemoryReservation> reserve_gpu_memory(std::size_t bytes){
    return reserve_gpu_memory(bytes,false);
}
std::shared_ptr<GpuMemoryReservation> reserve_gpu_memory(std::size_t bytes,bool top_down){
    const auto rounded=gpu_memory_charge(bytes);
    // 控制區塊的配置可能失敗，必須在鎖外完成且尚未啟用 reservation。
    struct Reservation final:GpuMemoryReservation { Reservation()=default; };
    auto result=std::make_shared<Reservation>();
    auto& p=pool();std::lock_guard lock(p.mutex);
    const auto fits=[&](const auto& range){return range.second>=rounded;};
    auto it=p.free.end();
    if(top_down){
        const auto reverse=std::find_if(p.free.rbegin(),p.free.rend(),fits);
        if(reverse!=p.free.rend())it=std::prev(reverse.base());
    }else it=std::find_if(p.free.begin(),p.free.end(),fits);
    if(it!=p.free.end()){
        const auto remain=it->second-rounded;
        const auto address=it->first+(top_down?remain:0);
        // 完整取走區間時直接沿用節點。拆分所需的配置先於 VA 登記，歸還時不配置。
        if(remain && !p.spare){
            decltype(p.free) scratch{{address,rounded}};
            p.spare=scratch.extract(scratch.begin());
        }
        // 優先沿用原池位址。若 WDDM 已保留該區間，配額照常扣除，另選可用虛擬位址。
        auto va=p.addresses.allocate(address,0,0,rounded,true);
        if(!va)va=p.addresses.allocate(0,base_address,0,rounded,true);
        if(!va)throw std::bad_alloc();
        if(!remain){
            result->release_node_=p.free.extract(it);
        }else{
            result->release_node_=std::move(p.spare);
            result->release_node_.key()=address;
            it->second=remain;
            if(!top_down){
                const auto next=std::next(it);
                auto node=p.free.extract(it);
                node.key()=address+rounded;
                p.free.insert(next,std::move(node));
            }
        }
        result->address_=va;result->size_=rounded;
        p.stats.used+=rounded;p.stats.peak=std::max(p.stats.peak,p.stats.used);++p.stats.allocations;
        return result;
    }
    ++p.stats.failures;p.stats.failed_bytes=rounded;
    if(p.stats.failures<=8 || !(p.stats.failures&1023U))std::fprintf(stderr,"gpu_memory_reserve_failed bytes=%llu used=%llu limit=%llu failures=%llu\n",static_cast<unsigned long long>(rounded),
        static_cast<unsigned long long>(p.stats.used),static_cast<unsigned long long>(p.stats.limit),static_cast<unsigned long long>(p.stats.failures));
    throw std::bad_alloc();
}
GpuMemoryReservation::~GpuMemoryReservation(){
    if(!size_)return;
    auto& p=pool();std::lock_guard lock(p.mutex);
    p.addresses.release_native(address_);
    const auto address=release_node_.key();auto size=size_;
    auto next=p.free.lower_bound(address);
    if(next!=p.free.end() && address+size==next->first){
        size+=next->second;
        auto node=p.free.extract(next++);
        if(!p.spare)p.spare=std::move(node);
    }
    p.stats.used-=size_;
    if(next!=p.free.begin()){
        auto previous=std::prev(next);
        if(previous->first+previous->second==address){
            previous->second+=size;
            if(!p.spare)p.spare=std::move(release_node_);
            return;
        }
    }
    release_node_.mapped()=size;
    p.free.insert(next,std::move(release_node_));
}
GpuMemoryStats gpu_memory_stats(){auto& p=pool();std::lock_guard lock(p.mutex);auto stats=p.stats;stats.largest_free=0;for(const auto& [address,size]:p.free){(void)address;stats.largest_free=std::max<std::uint64_t>(stats.largest_free,size);}return stats;}
GpuMemoryBudget gpu_memory_budget(bool local){
    if(!local)return {};
    auto& p=pool();std::lock_guard lock(p.mutex);
    return {p.stats.limit,p.stats.used,p.stats.limit,p.reservation};
}
bool set_gpu_memory_reservation(bool local,std::uint64_t bytes){
    if(!local)return bytes==0;
    auto& p=pool();std::lock_guard lock(p.mutex);
    if(bytes>p.stats.limit)return false;
    p.reservation=bytes;return true;
}
std::uint32_t reserve_gpu_virtual_address(std::uint64_t base,std::uint64_t minimum,std::uint64_t maximum,
                                          std::uint64_t bytes,std::uint64_t& address){
    constexpr auto alignment=GpuVirtualAddressSpace::granularity;
    if(!bytes || (bytes%alignment) || (base%alignment) ||
       (!base && ((minimum%alignment) || (maximum%alignment) || (maximum && maximum<=minimum))))
        return 0xc000000dU;
    auto& p=pool();std::lock_guard lock(p.mutex);
    try{
        const auto result=p.addresses.allocate(base,minimum,maximum,bytes,false);
        if(!result)return 0xc0000017U;
        address=result;
        return 0;
    }catch(const std::bad_alloc&){return 0xc0000017U;}
}
std::uint32_t free_gpu_virtual_address(std::uint64_t base,std::uint64_t bytes){
    if(!base || (base%4096) || !bytes || (bytes%4096))return 0xc000000dU;
    auto& p=pool();std::lock_guard lock(p.mutex);
    try{return p.addresses.release_guest(base,bytes)?0:0xc000000dU;}
    catch(const std::bad_alloc&){return 0xc0000017U;}
}
std::uint32_t map_gpu_virtual_address(std::uint64_t base,std::uint64_t minimum,std::uint64_t maximum,
                                      std::uint64_t bytes,const GpuVaBinding& binding,std::uint64_t& result){
    auto& p=pool();std::lock_guard lock(p.mutex);
    try{return p.addresses.map(base,minimum,maximum,bytes,binding,result);}
    catch(const std::bad_alloc&){return GpuVirtualAddressSpace::no_memory;}
}
void release_gpu_virtual_mappings(std::uint64_t allocation){
    auto& p=pool();std::lock_guard lock(p.mutex);
    p.addresses.release_allocation(allocation);
}
GpuVaPage resolve_gpu_virtual_address(std::uint64_t address){
    auto& p=pool();std::lock_guard lock(p.mutex);
    return p.addresses.resolve(address);
}
bool bind_native_gpu_virtual_storage(std::uint64_t address,std::uint64_t bytes,std::weak_ptr<const void> storage){
    auto& p=pool();std::lock_guard lock(p.mutex);
    return p.addresses.bind_native_storage(address,bytes,std::move(storage));
}
std::uint32_t prepare_gpu_virtual_update(GpuVaUpdate& update){
    auto& p=pool();std::lock_guard lock(p.mutex);
    return p.addresses.prepare(update)?0:GpuVirtualAddressSpace::invalid;
}
std::uint32_t apply_gpu_virtual_update(const GpuVaUpdate& update){
    auto& p=pool();std::lock_guard lock(p.mutex);
    try{p.addresses.apply(update);return 0;}
    catch(const std::bad_alloc&){return GpuVirtualAddressSpace::no_memory;}
}
std::string gpu_memory_diagnostics(){
    const auto s=gpu_memory_stats();std::ostringstream out;
    out<<"gpu_memory_limit_bytes="<<s.limit<<" gpu_memory_used_bytes="<<s.used<<" gpu_memory_peak_bytes="<<s.peak<<" gpu_memory_allocations="<<s.allocations<<'\n';
    return out.str();
}
}
