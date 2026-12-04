#include "vidpn_ownership.hpp"
#include "windows_display_identity.hpp"
#include "x64arm/kmt_command_context.hpp"
#include "x64arm/gpu_memory.hpp"
#include "kmt_gpu_va_update.hpp"
#include "kmt_allocation_cache.hpp"
#include "kmt_tracked_workload.hpp"
#include "kmt_primary_surface.hpp"
#include "kmt_present_data.hpp"
#include "kmt_native_fence.hpp"
#include "kmt_device_removal.hpp"
#include "kmt_trim_notification.hpp"
#include "kmt_bundle.hpp"
#include "kmt_display_format.hpp"
#include "kmt_shared_access.hpp"
#include "kmt_render_buffers.hpp"
#include "x64arm/display_gamma.hpp"
// D3DKMT 配置與資源共享家族（gdi32）：CreateAllocation(2)／DestroyAllocation(2)、QueryResourceInfo(FromNtHandle)、
// OpenResource(2)／OpenResourceFromNtHandle、ShareObjects、OpenNtHandleFromName、OpenSyncObjectFromNtHandle(2)、
// OpenSyncObjectNtHandleFromName、OpenKeyedMutexFromNtHandle 與 Escape。
// 配置可保存系統記憶體或區段。駐留時釘住原頁並計入共用 GPU 配額，開啟共用資源的裝置可持有同一份頁。
// 共用 NT handle 以唯讀區段保存序列化描述，具名開啟沿用一般區段的名稱語義。同一程序直接指回原物件，
// 其他程序由描述重建資源（keyed mutex 與同步物件的狀態不跨程序，只能在建立它的程序內開啟）。
#include "x64arm/windows_services.hpp"
#include "service_callback_task.hpp"
#include <algorithm>
#include <numeric>

namespace x64arm {
void KmtDisplayBacking::operator()(GuiState::KmtBacking* item)const{
    if(item->gpu_va_allocation)release_gpu_virtual_mappings(item->gpu_va_allocation->id);
    delete item;
}
struct KmtResidentPages {
    std::weak_ptr<GuiState::KmtBacking> source;
    std::shared_ptr<GpuMemoryReservation> charge;
    std::shared_ptr<const std::vector<GuestMemory::PinnedSlice>> pins;
    std::shared_ptr<void> metal;
};
namespace {
constexpr std::uint32_t kmt_ok=0,kmt_invalid=0xc000000dU,kmt_no_memory=0xc0000017U,kmt_not_supported=0xc00000bbU,kmt_too_small=0xc0000023U;
constexpr std::uint32_t kmt_denied=0xc0000022U,kmt_removed=0xc00002b6U;
constexpr std::uint32_t share_magic=0x53544d4bU; // 'KMTS'
constexpr std::uint32_t share_sync=4U,share_monitored_fence=8U,share_resource_identity=16U;
constexpr unsigned resource_identity_bytes=20;
constexpr std::size_t private_limit=1U<<20;
struct ShareBlob {
    std::uint32_t pid{},flags{};std::uint64_t resource{},mutex{},sync{};
    std::vector<std::uint8_t> runtime,driver,mutex_data;std::vector<std::vector<std::uint8_t>> allocations;
    KmtResourceIdentity origin{};
};
void put32(std::vector<std::uint8_t>& out,std::uint32_t value){for(unsigned i=0;i<4;++i)out.push_back(static_cast<std::uint8_t>(value>>(8*i)));}
void put64(std::vector<std::uint8_t>& out,std::uint64_t value){for(unsigned i=0;i<8;++i)out.push_back(static_cast<std::uint8_t>(value>>(8*i)));}
std::vector<std::uint8_t> serialize(const ShareBlob& blob){
    std::vector<std::uint8_t> out;put32(out,share_magic);put32(out,1);put32(out,blob.pid);
    put32(out,blob.flags|(blob.origin?share_resource_identity:0));
    put64(out,blob.resource);put64(out,blob.mutex);put64(out,blob.sync);
    put32(out,static_cast<std::uint32_t>(blob.runtime.size()));put32(out,static_cast<std::uint32_t>(blob.driver.size()));
    put32(out,static_cast<std::uint32_t>(blob.allocations.size()));put32(out,static_cast<std::uint32_t>(blob.mutex_data.size()));
    out.insert(out.end(),blob.runtime.begin(),blob.runtime.end());out.insert(out.end(),blob.driver.begin(),blob.driver.end());
    for(const auto& item:blob.allocations){put32(out,static_cast<std::uint32_t>(item.size()));out.insert(out.end(),item.begin(),item.end());}
    out.insert(out.end(),blob.mutex_data.begin(),blob.mutex_data.end());
    // v1 標頭及既有資料的偏移維持固定，最後附上資源原始建立者的身分。
    if(blob.origin){put32(out,blob.origin.creator.pid);put64(out,blob.origin.creator.birth);put64(out,blob.origin.object);}
    return out;
}
std::optional<ShareBlob> deserialize(std::span<const std::uint8_t> in){
    std::size_t at=0;bool ok=true;
    const auto get32=[&]{if(at+4>in.size()){ok=false;return 0U;}std::uint32_t v=0;for(unsigned i=0;i<4;++i)v|=std::uint32_t(in[at+i])<<(8*i);at+=4;return v;};
    const auto get64=[&]{const std::uint64_t low=get32();return low|(std::uint64_t{get32()}<<32);};
    const auto bytes=[&](std::uint32_t size){std::vector<std::uint8_t> out;if(size>private_limit || at+size>in.size()){ok=false;return out;}out.assign(in.begin()+static_cast<std::ptrdiff_t>(at),in.begin()+static_cast<std::ptrdiff_t>(at+size));at+=size;return out;};
    if(get32()!=share_magic || get32()!=1)return std::nullopt;
    ShareBlob blob;blob.pid=get32();blob.flags=get32();blob.resource=get64();blob.mutex=get64();blob.sync=get64();
    const auto runtime=get32(),driver=get32(),count=get32(),mutex=get32();if(!ok || count>4096)return std::nullopt;
    blob.runtime=bytes(runtime);blob.driver=bytes(driver);for(std::uint32_t i=0;i<count && ok;++i)blob.allocations.push_back(bytes(get32()));
    blob.mutex_data=bytes(mutex);
    if(blob.flags&share_resource_identity){
        blob.origin={{get32(),get64()},get64()};
        if(!(blob.flags&1U) || !blob.origin)ok=false;
    }
    if(!ok)return std::nullopt;return blob;
}
struct BundleMember {
    kmt_bundle::Attributes attributes;
    std::vector<std::uint8_t> data;
    std::optional<std::uint32_t> fence_access;
};
std::vector<std::uint8_t> serialize_bundle(std::span<const BundleMember> objects){
    std::vector<std::uint8_t> out;
    put32(out,static_cast<std::uint32_t>(objects.size()));
    for(const auto& item:objects){
        const auto& attr=item.attributes;
        const auto size=16+2*attr.name.size()+attr.security.size()+item.data.size();
        if(size>kmt_bundle::maximum_bytes-out.size())throw std::bad_alloc();
        put32(out,static_cast<std::uint32_t>(attr.name.size()));
        put32(out,static_cast<std::uint32_t>(attr.security.size()));
        put32(out,static_cast<std::uint32_t>(item.data.size()));
        put32(out,(attr.inherit?1U:0U)|(item.fence_access?2U|(*item.fence_access<<2):0U));
        for(const auto c:attr.name){out.push_back(static_cast<std::uint8_t>(c));out.push_back(static_cast<std::uint8_t>(c>>8));}
        out.insert(out.end(),attr.security.begin(),attr.security.end());
        out.insert(out.end(),item.data.begin(),item.data.end());
    }
    return out;
}
std::optional<std::vector<BundleMember>> deserialize_bundle(std::span<const std::uint8_t> in){
    if(in.size()<4)return {};
    const auto word=[&](std::size_t at){
        std::uint32_t value=0;
        for(unsigned i=0;i<4;++i)value|=std::uint32_t(in[at+i])<<(i*8);
        return value;
    };
    const auto count=word(0);
    if(!count || count>kmt_bundle::maximum_members)return {};
    std::vector<BundleMember> objects;
    in=in.subspan(4);
    for(unsigned i=0;i<count;++i){
        if(in.size()<16)return {};
        const auto chars=word(0),acl=word(4),data=word(8),flags=word(12);
        const bool fence=(flags&2U)!=0;
        if(chars>=260 || !acl || (flags&~(fence?15U:1U)) || (fence?data!=0:!data) ||
           16+2*std::uint64_t(chars)+acl+data>in.size())return {};
        in=in.subspan(16);
        auto& item=objects.emplace_back();
        for(unsigned j=0;j<chars;++j)item.attributes.name.push_back(static_cast<char16_t>(in[2*j]|(in[2*j+1]<<8)));
        in=in.subspan(2*chars);
        item.attributes.security.assign(in.begin(),in.begin()+acl);
        in=in.subspan(acl);
        item.data.assign(in.begin(),in.begin()+data);
        in=in.subspan(data);
        item.attributes.inherit=(flags&1U)!=0;
        if(fence)item.fence_access=flags>>2;
    }
    return objects;
}
std::uint32_t capture_share_member(const GuiState& gui,std::uint32_t handle,ShareBlob& blob){
    if(const auto resource=gui.kmt_resource_handles.find(handle);resource!=gui.kmt_resource_handles.end() && !(blob.flags&1U)){
        const auto& item=gui.kmt_resources.at(resource->second.object);
        if(std::any_of(item.backings.begin(),item.backings.end(),[](const auto& b){return is_kmt_primary_mapping(b.second->section);}))return kmt_invalid;
        blob.flags|=1U;blob.resource=resource->second.object;
        blob.runtime=item.runtime_data;blob.driver=item.driver_data;blob.allocations=item.allocations;
    }else if(const auto mutex=gui.kmt_mutex_handles.find(handle);mutex!=gui.kmt_mutex_handles.end() && !(blob.flags&2U)){
        blob.flags|=2U;blob.mutex=mutex->second;blob.mutex_data=gui.kmt_mutexes.at(mutex->second).private_data;
    }else if(const auto sync=gui.kmt_sync_handles.find(handle);sync!=gui.kmt_sync_handles.end() && !(blob.flags&share_sync)){
        const auto& object=gui.kmt_sync_objects.at(sync->second);
        if(object.queue_owned)return kmt_invalid;
        if(native_fence(object))return kmt_not_supported;
        blob.flags|=share_sync;
        if(object.type==5)blob.flags|=share_monitored_fence;
        blob.sync=sync->second;
    }else return kmt_invalid;
    return kmt_ok;
}
std::vector<std::uint8_t> read_private(const GuestMemory& memory,std::uint64_t pointer,std::uint64_t size){
    if(!size)return {};if(!pointer || size>private_limit)throw std::invalid_argument("private data");
    std::vector<std::uint8_t> out(static_cast<std::size_t>(size));memory.read(GuestAddress{pointer},out);return out;
}
std::shared_ptr<const KmtResidentPages> resident_pages(const GuiState& gui,std::uint64_t entry,const GuiState::KmtBacking* backing){
    if(backing && backing->resource_pin)return backing->resource_pin;
    for(const auto& [handle,device]:gui.kmt_devices){
        const auto found=device.residency.find(entry);
        if(found!=device.residency.end())return found->second.pages;
    }
    return {};
}
void pin_kmt_pages(KmtResidentPages& pages,GuestMemory& memory,std::uint64_t base,std::size_t bytes){
    pages.pins=std::make_shared<std::vector<GuestMemory::PinnedSlice>>(memory.pin_data_pages(GuestAddress{base},bytes,Access::Read));
    std::vector<KmtPageRange> ranges;
    for(const auto& pin:*pages.pins){
        const auto& slice=pin.storage;
        const auto& backing=*slice.backing;
        // 一般檔案映射可由外部截短，客體頁鎖仍然有效，Metal 只直接包裝位置及長度穩定的儲存。
        if(backing.external() && !backing.stable_shared())return;
        if(!ranges.empty() && ranges.back().storage.data()==backing.data() &&
           ranges.back().offset+ranges.back().length==slice.offset){
            ranges.back().length+=slice.size;
        }else ranges.push_back({{backing.data(),backing.size()},slice.offset,slice.size});
    }
    pages.metal=make_kmt_resident_buffers(ranges,pages.pins);
}
}
#include "windows_d3dkmt_process_offers.inc"
std::span<const WindowsServiceDescriptor> d3dkmt_resource_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"win32u.dll","NtGdiDdDDICreatePagingQueue",1},{"win32u.dll","NtGdiDdDDIDestroyPagingQueue",1},
        {"win32u.dll","NtGdiDdDDIOfferAllocations",1},{"win32u.dll","NtGdiDdDDIReclaimAllocations",1},
        {"win32u.dll","NtGdiDdDDIReclaimAllocations2",1},{"win32u.dll","NtGdiDdDDIQueryAllocationResidency",1},
        {"win32u.dll","NtGdiDdDDIGetAllocationPriority",1},{"win32u.dll","NtGdiDdDDISetAllocationPriority",1},
        {"gdi32.dll","D3DKMTGetSharedResourceAdapterLuid",1},
        {"gdi32.dll","D3DKMTConfigureSharedResource",1},{"gdi32.dll","D3DKMTCheckSharedResourceAccess",1},
        {"gdi32.dll","D3DKMTGetResourcePresentPrivateDriverData",1},{"win32u.dll","NtGdiDdDDIGetResourcePresentPrivateDriverData",1},
        {"gdi32.dll","D3DKMTGetSharedPrimaryHandle",1},{"d3d11.dll","D3DKMTGetSharedPrimaryHandle",1},
        {"win32u.dll","NtGdiDdDDIGetSharedPrimaryHandle",1},
        {"gdi32.dll","D3DKMTDestroyDevice",1},
        {"win32u.dll","NtDxgkPinResources",1},{"win32u.dll","NtDxgkUnpinResources",1},
        {"win32u.dll","NtGdiDdDDIPinDirectFlipResources",1},{"win32u.dll","NtGdiDdDDIUnpinDirectFlipResources",1},
        {"gdi32.dll","D3DKMTPinResources",1},{"gdi32.dll","D3DKMTUnpinResources",1},
        {"gdi32.dll","D3DKMTPinDirectFlipResources",1},{"gdi32.dll","D3DKMTUnpinDirectFlipResources",1},
        {"gdi32.dll","D3DKMTMapGpuVirtualAddress",1},{"gdi32.dll","D3DKMTUpdateGpuVirtualAddress",1},
        {"gdi32.dll","D3DKMTInvalidateCache",1},{"gdi32.dll","D3DKMTUpdateAllocationProperty",1},
        {"gdi32.dll","D3DKMTReserveGpuVirtualAddress",1},{"gdi32.dll","D3DKMTFreeGpuVirtualAddress",1},
        {"gdi32.dll","D3DKMTMakeResident",1},{"gdi32.dll","D3DKMTEvict",1},
        {"gdi32.dll","D3DKMTCreateHwQueue",1},{"gdi32.dll","D3DKMTDestroyHwQueue",1},
        {"gdi32.dll","D3DKMTCreateContext",1},{"gdi32.dll","D3DKMTCreateContextVirtual",1},
        {"gdi32.dll","D3DKMTGetContextSchedulingPriority",1},{"gdi32.dll","D3DKMTSetContextSchedulingPriority",1},
        {"gdi32.dll","D3DKMTGetContextInProcessSchedulingPriority",1},{"gdi32.dll","D3DKMTSetContextInProcessSchedulingPriority",1},
        {"gdi32.dll","D3DKMTCreateHwContext",1},{"gdi32.dll","D3DKMTDestroyContext",1},{"gdi32.dll","D3DKMTDestroyHwContext",1},
        {"gdi32.dll","D3DKMTCreateAllocation",1},{"gdi32.dll","D3DKMTCreateAllocation2",1},{"gdi32.dll","D3DKMTDestroyAllocation",1},{"gdi32.dll","D3DKMTDestroyAllocation2",1},
        {"gdi32.dll","D3DKMTLock",1},{"gdi32.dll","D3DKMTLock2",1},
        {"gdi32.dll","D3DKMTUnlock",1},{"gdi32.dll","D3DKMTUnlock2",1},
        {"gdi32.dll","D3DKMTGetRuntimeData",1},{"gdi32.dll","D3DKMTQueryResourceInfo",1},{"gdi32.dll","D3DKMTQueryResourceInfoFromNtHandle",1},
        {"gdi32.dll","D3DKMTOpenResource",1},{"gdi32.dll","D3DKMTOpenResource2",1},{"gdi32.dll","D3DKMTOpenResourceFromNtHandle",1},
        {"gdi32.dll","D3DKMTShareObjects",5,0,0,0x9},{"gdi32.dll","D3DKMTOpenNtHandleFromName",1},{"gdi32.dll","D3DKMTOpenSyncObjectNtHandleFromName",1},
        {"gdi32.dll","D3DKMTCreateBundleObject",1},{"gdi32.dll","D3DKMTExtractBundleObject",1},{"gdi32.dll","D3DKMTOpenBundleObjectNtHandleFromName",1},
        {"gdi32.dll","D3DKMTOpenSyncObjectFromNtHandle",1},{"gdi32.dll","D3DKMTOpenSyncObjectFromNtHandle2",1},{"gdi32.dll","D3DKMTOpenKeyedMutexFromNtHandle",1},
        {"gdi32.dll","D3DKMTSetGammaRamp",1},{"gdi32.dll","D3DKMTAdjustFullscreenGamma",1},
        {"gdi32.dll","D3DKMTRegisterTrimNotification",1},{"gdi32.dll","D3DKMTUnregisterTrimNotification",1},
        {"gdi32.dll","D3DKMTFlushHeapTransitions",1},{"internal-kmt-trim","Deliver",1},
        {"gdi32.dll","D3DKMTEscape",1},{"d3d11.dll","D3DKMTEscape",1},
        {"win32u.dll","NtGdiDdDDIEscape",1}};
    return table;
}
std::optional<std::uint32_t> WindowsServices::invoke_d3dkmt_resource(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    const auto name=service.symbol;const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto self_identity=[this]{return ProcessIdentity{process_id(),process_identity_birth()};};
    const auto resource_identity=[this,self_identity](std::uint64_t resource){
        return kmt_imported_resource(dxcore_,resource).value_or(KmtResourceIdentity{self_identity(),resource});
    };
#include "windows_d3dkmt_trim_notifications.inc"
#include "windows_d3dkmt_bundle.inc"
#include "windows_d3dkmt_gpu_va.inc"
    const auto new_handle=[this]{return gui_.next_kmt_sync+=4;};
    // 本機資源 handle 全部關閉、也沒有全域共用 handle 時釋放資源。
    const auto unmap_locked_sections=[&](const GuiState::KmtAllocation& allocation){
        for(const auto view:allocation.section_views)if(view)(void)unmap_file_view(memory,view,true);
    };
    const auto has_resource_pins=[&](std::uint64_t object){
        return std::any_of(gui_.kmt_resource_handles.begin(),gui_.kmt_resource_handles.end(),[&](const auto& item){
            return item.second.object==object && item.second.pins;
        });
    };
    const auto drop_unused_pins=[&](std::uint64_t object){
        if(!has_resource_pins(object))
            for(auto& [entry,storage]:gui_.kmt_resources.at(object).backings)storage->resource_pin.reset();
    };
    const auto release_resource=[&](std::uint64_t object){
        const bool used=std::any_of(gui_.kmt_resource_handles.begin(),gui_.kmt_resource_handles.end(),[&](const auto& item){return item.second.object==object;});
        drop_unused_pins(object);
        if(!used){gui_.kmt_resources.erase(object);kmt_present_data::erase(dxcore_,object);forget_kmt_imported_resource(dxcore_,object);
            std::erase_if(gui_.kmt_resource_shared,[&](const auto& item){return item.second==object;});
            std::erase_if(gui_.kmt_allocations,[&](const auto& item){
                if(item.second.resource!=object)return false;
                unmap_locked_sections(item.second);return true;
            });}
    };
    // 開啟資源的共同部分：建立本機資源與配置 handle，複製執行階段、資源驅動資料，並把各配置的驅動資料接續寫入總緩衝區。
    struct OpenFields {std::uint64_t count,info,runtime,runtime_size,driver,driver_size,total,total_size,resource;bool second;};
    const auto open_resource=[&](std::uint32_t device,std::uint64_t object,const OpenFields& f,std::uint64_t p,const GuiState::KmtResource* primary=nullptr)->std::uint32_t{
        const auto& resource=primary?*primary:gui_.kmt_resources.at(object);
        const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{p+f.count},32));
        if(count!=resource.allocations.size() || (count && !memory.load(GuestAddress{p+f.info},bits)))return kmt_invalid;
        const auto runtime=memory.load(GuestAddress{p+f.runtime},bits),driver=memory.load(GuestAddress{p+f.driver},bits);
        const auto fits=[&](std::uint64_t buffer,std::uint64_t size_at,std::size_t required){
            if(!required)return true;
            if(!buffer || memory.load(GuestAddress{p+size_at},32)<required)return false;
            memory.check(GuestAddress{buffer},required,Access::Write);return true;
        };
        const auto total=std::accumulate(resource.allocations.begin(),resource.allocations.end(),std::size_t{},[](auto sum,const auto& item){return sum+item.size();});
        const auto buffer=memory.load(GuestAddress{p+f.total},bits);
        if(!fits(runtime,f.runtime_size,resource.runtime_data.size()) || !fits(driver,f.driver_size,resource.driver_data.size()) ||
            !fits(buffer,f.total_size,total))return kmt_too_small;
        const auto info=memory.load(GuestAddress{p+f.info},bits);const auto stride=f.second?(x86_?48U:80U):(x86_?12U:24U);
        if(count)memory.check(GuestAddress{info},std::size_t{count}*stride,Access::Write);
        memory.check(GuestAddress{p+f.resource},4,Access::Write);
        if(!resource.runtime_data.empty())memory.write(GuestAddress{runtime},resource.runtime_data);
        if(!resource.driver_data.empty())memory.write(GuestAddress{driver},resource.driver_data);
        if(primary){object=gui_.next_kmt_object++;gui_.kmt_resources.emplace(object,*primary);}
        const auto local=new_handle();gui_.kmt_resource_handles.emplace(local,GuiState::KmtResourceHandle{device,0,object});
        std::uint64_t cursor=buffer;
        for(std::uint32_t i=0;i<count;++i){
            const auto entry=info+i*stride;const auto handle=new_handle();const auto& data=resource.allocations[i];
            auto& allocation=gui_.kmt_allocations.emplace(handle,GuiState::KmtAllocation{device,object,data,resource.allocation_ids[i],false}).first->second;
            if(auto it=resource.backings.find(allocation.entry);it!=resource.backings.end())allocation.backing=it->second;
            memory.store(GuestAddress{entry},32,handle);memory.store(GuestAddress{entry+unit},bits,data.empty()?0:cursor);memory.store(GuestAddress{entry+2*unit},32,data.size());
            if(f.second)memory.store(GuestAddress{entry+(x86_?16U:24U)},64,0); // 沒有 GPU 虛擬位址空間。
            if(!data.empty()){memory.write(GuestAddress{cursor},data);cursor+=data.size();}
        }
        memory.store(GuestAddress{p+f.resource},32,local);return kmt_ok;
    };
    const auto policy_directory=[this]{return processes_ && runtime_.network.external_io?mapping_session():std::string{};};
    const auto access_blob=[this,self_identity,resource_identity,policy_directory](const ShareBlob& blob){
        if(blob.origin)return kmt_shared_access(policy_directory(),blob.origin,self_identity());
        if(blob.pid==process_id() && gui_.kmt_resources.contains(blob.resource))
            return kmt_shared_access(policy_directory(),resource_identity(blob.resource),self_identity());
        return kmt_ok;
    };
    // NT handle（區段）的讀寫：區段內容為 ShareBlob。
    const auto read_share=[this](GuestState& s,GuestMemory& m,std::uint64_t handle)->std::optional<ShareBlob>{
        if(!handle)return std::nullopt;const auto view=nested_service(s,m,"kernel32.dll","MapViewOfFile",{handle,4,0,0,0});if(!view)return std::nullopt;
        std::optional<ShareBlob> blob;
        try{
            // 描述長度依標頭與各配置前的長度欄逐段累計；超出映射範圍視為無效的共用 handle。
            const auto u32=[&](std::uint64_t at){return static_cast<std::uint32_t>(m.load(GuestAddress{view+at},32));};
            if(u32(0)==share_magic){
                std::uint64_t size=56+std::uint64_t{u32(40)}+u32(44);
                for(std::uint32_t i=0,count=std::min(u32(48),4096U);i<count && size<=64*private_limit;++i)size+=4+std::uint64_t{u32(size)};
                size+=u32(52);
                if(u32(12)&share_resource_identity)size+=resource_identity_bytes;
                if(size<=64*private_limit){std::vector<std::uint8_t> whole(static_cast<std::size_t>(size));m.read(GuestAddress{view},whole);blob=deserialize(whole);}
            }
        }catch(const MemoryFault&){blob.reset();}
        (void)nested_service(s,m,"kernel32.dll","UnmapViewOfFile",{view});return blob;
    };
    const auto blob_resource=[this](const ShareBlob& blob)->std::optional<std::uint64_t>{
        if(!(blob.flags&1U))return std::nullopt;
        if(blob.pid==process_id() && gui_.kmt_resources.contains(blob.resource))return blob.resource;
        // 其他程序（或原資源已釋放）：依描述重建一份資源。
        GuiState::KmtResource resource;resource.shared=true;resource.runtime_data=blob.runtime;resource.driver_data=blob.driver;resource.allocations=blob.allocations;
        for(std::size_t i=0;i<blob.allocations.size();++i)resource.allocation_ids.push_back(gui_.next_kmt_object++);
        const auto object=gui_.next_kmt_object++;
        if(blob.origin)remember_kmt_imported_resource(dxcore_,object,blob.origin);
        gui_.kmt_resources.emplace(object,std::move(resource));return object;
    };
    // 具名開啟經 NtOpenSection 續行。ShareObjects 透過共用區段後端一次發布完整描述。
    if(name=="D3DKMTShareObjects" || name.find("NtHandleFromName")!=name.npos)
        return nested_continuation(state,memory,"D3DKMT 共用",[this,service,unit,bits,read_share,resource_identity](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall call(s,m,service);const auto finish=[&](std::uint32_t status){call.return_to(s,status);return std::optional<std::uint32_t>{};};
            const auto symbol=service.symbol;
            if(symbol=="D3DKMTOpenNtHandleFromName" || symbol=="D3DKMTOpenSyncObjectNtHandleFromName"){
                // {dwDesiredAccess, OBJECT_ATTRIBUTES*, hNtHandle（輸出）}：以 NtOpenSection 開啟具名的共用區段。
                const auto p=call(0);if(!p)co_return finish(kmt_invalid);const auto attributes=m.load(GuestAddress{p+unit},bits);if(!attributes)co_return finish(kmt_invalid);
                m.check(GuestAddress{p+2*unit},unit,Access::Write);
                const auto out=allocate_heap(m,8);if(!out)co_return finish(kmt_no_memory);
                const auto status=static_cast<std::uint32_t>(co_await service_callback::call(resolve("ntdll.dll","NtOpenSection").value,{out,0x5,attributes}));
                const auto handle=m.load(GuestAddress{out},bits);(void)free_heap(m,out,s);if(status)co_return finish(status);
                const auto blob=read_share(s,m,handle);
                bool valid=blob.has_value();
                if(valid && symbol=="D3DKMTOpenSyncObjectNtHandleFromName"){
                    valid=(blob->flags&share_sync) && (blob->flags&share_monitored_fence);
                    // 舊版區段沒有 fence 類型位元，本程序仍可從建立時的物件辨識。
                    if(!valid && (blob->flags&share_sync) && blob->pid==process_id()){
                        const std::lock_guard lock(graphics_mutex());
                        const auto sync=gui_.kmt_sync_objects.find(blob->sync);
                        valid=sync!=gui_.kmt_sync_objects.end() && sync->second.type==5 && !sync->second.closed;
                    }
                }
                if(!valid){(void)nested_service(s,m,"kernel32.dll","CloseHandle",{handle});co_return finish(kmt_invalid);}
                m.store(GuestAddress{p+2*unit},bits,handle);co_return finish(kmt_ok);
            }
            if(symbol=="D3DKMTShareObjects"){
                // (cObjects, hObjects[], OBJECT_ATTRIBUTES*, dwDesiredAccess, HANDLE*)：資源、keyed mutex、同步物件各至多一個。
                const auto count=static_cast<std::uint32_t>(call(0));const std::uint64_t list=call(1),attributes=call(2),out=call(4);
                if(!count || count>3 || !list || !out)co_return finish(kmt_invalid);
                std::shared_ptr<KmtNativeFence> native;
                const auto desired=static_cast<std::uint32_t>(call(3));
                if(count==1){
                    const auto handle=static_cast<std::uint32_t>(m.load(GuestAddress{list},32));
                    const std::lock_guard graphics_lock(graphics_mutex());
                    const auto found=gui_.kmt_sync_handles.find(handle);
                    if(found!=gui_.kmt_sync_handles.end()){
                        const auto& sync=gui_.kmt_sync_objects.at(found->second);
                        if(native_fence(sync)){
                            native=std::static_pointer_cast<KmtNativeFence>(sync.backing);
                            if(!(native->flags&KmtNativeFence::nt_security))co_return finish(kmt_invalid);
                            if((desired&~KmtNativeFence::all_rights) || !(desired&KmtNativeFence::read_right))co_return finish(kmt_invalid);
                            if(!kmt_fence_access(sync,handle,desired&3U))co_return finish(0xc0000022U);
                        }
                    }
                }
                if(native){
                    m.check(GuestAddress{out},unit,Access::Write);
                    std::uint64_t handle{};
                    if(const auto status=share_kmt_fence_section(m,*native,attributes,desired,handle))co_return finish(status);
                    m.store(GuestAddress{out},bits,handle);co_return finish(kmt_ok);
                }
                ShareBlob blob;blob.pid=process_id();
                {
                    const std::lock_guard lock(graphics_mutex());
                    for(std::uint32_t i=0;i<count;++i){
                        const auto handle=static_cast<std::uint32_t>(m.load(GuestAddress{list+i*4},32));
                        if(capture_share_member(gui_,handle,blob))co_return finish(kmt_invalid);
                    }
                    if(blob.resource)blob.origin=resource_identity(blob.resource);
                }
                if((blob.flags&2U) && !(blob.flags&1U))co_return finish(kmt_invalid); // keyed mutex 只能與資源一起共用。
                m.check(GuestAddress{out},unit,Access::Write);
                kmt_bundle::Attributes attr;
                if(const auto status=kmt_bundle_attributes(m,attributes,true,attr))co_return finish(status);
                const auto bytes=serialize(blob);
                std::uint64_t handle{};
                if(const auto status=kmt_bundle_section(attr,desired,false,bytes,handle))co_return finish(status);
                m.store(GuestAddress{out},bits,handle);co_return finish(kmt_ok);
            }
            co_return finish(kmt_invalid);
        });
    const std::lock_guard graphics_lock(graphics_mutex());
    const WindowsCall call(state,memory,service);const auto finish=[&](std::uint32_t status){call.return_to(state,status);return std::optional<std::uint32_t>{};};
    const auto p=call(0);if(!p)return finish(kmt_invalid);
    const auto find_primary=[&](std::uint32_t share)->std::shared_ptr<KmtPrimarySurface>{
        if((share>>28)!=0xd || !runtime_.network.external_io)return {};
        return open_kmt_primary_surface(mapping_session(),KmtPrimaryAction::open_share,{},share,kmt_primary_binding(processes_).current);
    };
    try{
        if(name=="D3DKMTConfigureSharedResource" || name=="D3DKMTCheckSharedResourceAccess"){
            const bool configure=name=="D3DKMTConfigureSharedResource";
            const auto handle=static_cast<std::uint32_t>(memory.load(GuestAddress{p+(configure?4:0)},32));
            const auto local=gui_.kmt_resource_handles.find(handle);
            if(local==gui_.kmt_resource_handles.end() || !gui_.kmt_resources.at(local->second.object).shared)return finish(kmt_invalid);
            const auto object=local->second.object;
            const auto origin=resource_identity(object);
            const auto device=gui_.kmt_devices.find(local->second.device);
            if(device==gui_.kmt_devices.end())return finish(kmt_invalid);
            const auto& failed=device->second.gpu_failed;
            if(failed && failed->load(std::memory_order_acquire))return finish(kmt_removed);
            auto client=configure?0U:static_cast<std::uint32_t>(memory.load(GuestAddress{p+4},32));
            std::optional<bool> allowed;
            if(configure){
                const auto owner=memory.load(GuestAddress{p},32),dwm=memory.load(GuestAddress{p+8},8);
                const auto process_at=x86_?12U:16U;
                const auto process=memory.load(GuestAddress{p+process_at},bits);
                const auto allow=memory.load(GuestAddress{p+process_at+unit},8);
                if(owner!=device->first || dwm>1 || allow>1 || bool(process)==bool(dwm))return finish(kmt_invalid);
                const auto created=std::any_of(gui_.kmt_allocations.begin(),gui_.kmt_allocations.end(),[&](const auto& entry){
                    const auto& allocation=entry.second;
                    return allocation.resource==object && allocation.device==owner && allocation.owner;
                });
                if(!created || origin.creator!=self_identity() || origin.object!=object)return finish(kmt_denied);
                if(dwm)return finish(kmt_not_supported);
                client=process_handle_pid(process,0x1000U);
                if(!client)return finish(process_handle_pid(process,0)?kmt_denied:kmt_invalid);
                allowed=allow!=0;
            }
            if(!client)return finish(kmt_invalid);
            const auto target=process_identity::query(client);
            if(!target.live(target.identity))return finish(kmt_invalid);
            return finish(kmt_shared_access(policy_directory(),origin,target.identity,allowed));
        }
        if(name=="D3DKMTGetResourcePresentPrivateDriverData" || name=="NtGdiDdDDIGetResourcePresentPrivateDriverData"){
            const auto resource=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
            const auto found=gui_.kmt_resource_handles.find(resource);
            if(found==gui_.kmt_resource_handles.end())return finish(kmt_invalid);
            const auto capacity=memory.load(GuestAddress{p+4},32);
            const auto buffer=memory.load(GuestAddress{p+8},bits);
            const auto present=kmt_present_data::get(dxcore_,found->second.object);
            const auto size=present?present->size():0;
            memory.check(GuestAddress{p+4},4,Access::Write);
            if(!capacity || capacity<size){
                memory.store(GuestAddress{p+4},32,size);
                return finish(0xc0000206U); // STATUS_INVALID_BUFFER_SIZE
            }
            if(size && !buffer)return finish(kmt_invalid);
            if(size)memory.write(GuestAddress{buffer},*present);
            memory.store(GuestAddress{p+4},32,size);
            return finish(kmt_ok);
        }
        if(name=="D3DKMTGetSharedPrimaryHandle" || name=="NtGdiDdDDIGetSharedPrimaryHandle"){
            const auto adapter=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
            if(!gui_.kmt_adapters.contains(adapter) || memory.load(GuestAddress{p+4},32))return finish(kmt_invalid);
            memory.check(GuestAddress{p+8},4,Access::Write);
            const auto primary=kmt_desktop_primary();
            memory.store(GuestAddress{p+8},32,primary && primary->pixels?primary->share:0);
            return finish(kmt_ok);
        }
        if(name=="D3DKMTSetGammaRamp" || name=="D3DKMTAdjustFullscreenGamma")try{
            const bool adjust=name=="D3DKMTAdjustFullscreenGamma";
            const auto owner=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
            if(memory.load(GuestAddress{p+4},32)!=0 ||
               (adjust?!gui_.kmt_adapters.contains(owner):!gui_.kmt_devices.contains(owner)))return finish(kmt_invalid);
            const auto load_float=[&](std::uint64_t at){return std::bit_cast<float>(static_cast<std::uint32_t>(memory.load(GuestAddress{at},32)));};
            const bool available=runtime_.network.external_io && native_gui_!=nullptr;
            if(adjust){
                DisplayGammaAdjustment rgb;
                for(unsigned c=0;c<3;++c){rgb.scale[c]=load_float(p+8+4*c);rgb.offset[c]=load_float(p+20+4*c);}
                if(!rgb.valid())return finish(kmt_invalid);
                return finish(available && native_gui_->adjust_fullscreen_gamma(rgb)?kmt_ok:kmt_not_supported);
            }
            const auto type=memory.load(GuestAddress{p+8},32);
            const auto pointer_offset=x86_?12U:16U;
            const auto data=memory.load(GuestAddress{p+pointer_offset},bits),size=memory.load(GuestAddress{p+pointer_offset+unit},32);
            if(type==1){
                if(size)return finish(kmt_invalid);
                return finish(available && native_gui_->reset_gamma_ramp()?kmt_ok:kmt_not_supported);
            }
            if(type!=2 && type!=3)return finish(kmt_invalid);
            constexpr unsigned dxgi_bytes=24+1025*12;
            if(!data || size!=(type==2?sizeof(DisplayGammaRamp):dxgi_bytes))return finish(kmt_invalid);
            memory.check(GuestAddress{data},size,Access::Read);
            DisplayGammaRamp ramp;
            if(type==2)memory.read(GuestAddress{data},std::span(reinterpret_cast<std::uint8_t*>(ramp.data()),sizeof(ramp)));
            else ramp=dxgi_display_gamma([&](unsigned offset){return load_float(data+offset);});
            return finish(available && native_gui_->set_gamma_ramp(ramp)?kmt_ok:kmt_not_supported);
        }catch(const MemoryFault&){return finish(0xc0000005U);}
         catch(const std::bad_alloc&){return finish(kmt_no_memory);}
        const auto backed=[&](const GuiState::KmtBacking& b){return b.section || (b.address && memory.mapped(GuestAddress{b.address}));};
        const auto close_queue=[&](const GuiState::KmtPagingQueue& queue){
            const auto object=gui_.kmt_sync_handles.at(queue.sync);
            const auto address=gui_.kmt_sync_objects.at(object).cpu_address;
            (void)nested_service(state,memory,"kernel32.dll","VirtualFree",{address,0,0x8000});
            gui_.kmt_sync_handles.erase(queue.sync);
            gui_.kmt_sync_objects.erase(object);
            kmt_wake_waiters();
        };
#include "windows_d3dkmt_lock.inc"
#include "windows_d3dkmt_context.inc"
#include "windows_d3dkmt_residency.inc"
#include "windows_d3dkmt_allocation_properties.inc"
        if(name=="D3DKMTReserveGpuVirtualAddress" || name=="D3DKMTFreeGpuVirtualAddress")try{
            const auto adapter=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
            if(!gui_.kmt_adapters.contains(adapter))return finish(kmt_invalid);
            const auto read64=[&](unsigned offset){return memory.load(GuestAddress{p+offset},64);};
            const auto base=read64(8);
            if(name=="D3DKMTFreeGpuVirtualAddress")return finish(free_gpu_virtual_address(base,read64(16)));
            if(memory.load(GuestAddress{p+40},32) || read64(48) || read64(64))return finish(kmt_invalid);
            const auto minimum=read64(16),maximum=read64(24),size=read64(32);
            memory.check(GuestAddress{p+56},8,Access::Write);
            std::uint64_t address{};
            if(const auto status=reserve_gpu_virtual_address(base,minimum,maximum,size,address))return finish(status);
            try{memory.store(GuestAddress{p+56},64,address);}
            catch(const MemoryFault&){(void)free_gpu_virtual_address(address,size);throw;}
            return finish(kmt_ok);
        }catch(const MemoryFault&){return finish(0xc0000005U);}

        if(name=="NtGdiDdDDICreatePagingQueue"){
            const auto device=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
            const auto priority=static_cast<std::int32_t>(memory.load(GuestAddress{p+4},32));
            if(!gui_.kmt_devices.contains(device) || priority< -1 || priority>1 || memory.load(GuestAddress{p+16+unit},32))return finish(kmt_invalid);
            memory.check(GuestAddress{p+8},8+unit,Access::Write);
            if(gui_.kmt_sync_handles.size()>=4096)return finish(kmt_no_memory);
            const auto address=nested_service(state,memory,"kernel32.dll","VirtualAlloc",{0,4096,0x3000,2});
            if(!address)return finish(kmt_no_memory);
            const auto object=gui_.next_kmt_object++;
            const auto fence=new_handle();
            const auto handle=new_handle();
            GuiState::KmtSync sync;sync.type=5;sync.device=device;sync.cpu_address=address;sync.queue_owned=true;
            gui_.kmt_sync_objects.emplace(object,sync);
            gui_.kmt_sync_handles.emplace(fence,object);
            gui_.kmt_paging_queues.emplace(handle,GuiState::KmtPagingQueue{device,fence,priority});
            memory.store(GuestAddress{p+8},32,handle);memory.store(GuestAddress{p+12},32,fence);
            memory.store(GuestAddress{p+16},bits,address);return finish(kmt_ok);
        }
        if(name=="NtGdiDdDDIDestroyPagingQueue"){
            const auto q=gui_.kmt_paging_queues.find(static_cast<std::uint32_t>(memory.load(GuestAddress{p},32)));
            if(q==gui_.kmt_paging_queues.end())return finish(kmt_invalid);
            close_queue(q->second);gui_.kmt_paging_queues.erase(q);return finish(kmt_ok);
        }
        if(name=="NtGdiDdDDIOfferAllocations" || name.starts_with("NtGdiDdDDIReclaimAllocations")){
            const bool offer=name=="NtGdiDdDDIOfferAllocations",second=name.ends_with('2');
            auto device=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
            if(second){
                const auto q=gui_.kmt_paging_queues.find(device);
                if(q==gui_.kmt_paging_queues.end())return finish(kmt_invalid);
                device=q->second.device;
            }
            const auto owner=gui_.kmt_devices.find(device);
            if(owner==gui_.kmt_devices.end())return finish(kmt_invalid);
            const auto base=p+(second?8:unit);
            const auto resources=memory.load(GuestAddress{base},bits),allocations=memory.load(GuestAddress{base+unit},bits);
            const auto count=memory.load(GuestAddress{second?p+4:base+(offer?2:3)*unit},32);
            if(!count || bool(resources)==bool(allocations))return finish(kmt_invalid);
            const auto list=resources?resources:allocations;
            memory.check(GuestAddress{list},count*4,Access::Read);
            std::uint32_t priority{},flags{};
            if(offer){
                priority=static_cast<std::uint32_t>(memory.load(GuestAddress{base+2*unit+4},32));
                flags=static_cast<std::uint32_t>(memory.load(GuestAddress{base+2*unit+8},32));
                if(!priority || priority>4 || (flags&~3U))return finish(kmt_invalid);
            }
            const auto output=offer?0:memory.load(GuestAddress{base+2*unit},bits);
            if(output)memory.check(GuestAddress{output},count*4,Access::Write);
            const auto fence=p+(x86_?24U:32U);
            if(second)memory.check(GuestAddress{fence},8,Access::Write);
            auto& offers=owner->second.offers;
            std::map<std::uint64_t,GuiState::KmtOffer> batch;
            std::vector<std::uint32_t> results;
            std::set<std::uint64_t> locked;
            if(offer)for(const auto& [handle,allocation]:gui_.kmt_allocations)
                if(allocation.locks)locked.insert(allocation.entry);
            for(std::uint64_t i=0;i<count;++i){
                std::uint32_t result=0;
                const auto add=[&](std::uint64_t id,const std::shared_ptr<GuiState::KmtBacking>& storage){
                    const auto old=offers.find(id);
                    if(offer && storage && storage->decommitted)return false;
                    const bool resident=storage && backed(*storage);
                    if(offer!=(old==offers.end()))return false;
                    if(locked.contains(id))return false;
                    if(!offer && storage && storage->decommitted)result=std::max(result,second?2U:1U);
                    else if(!offer && old->second.backed && !resident)
                        result=std::max(result,second && (old->second.flags&2U)?2U:1U);
                    batch.emplace(id,GuiState::KmtOffer{priority,flags,resident});
                    return true;
                };
                const auto handle=static_cast<std::uint32_t>(memory.load(GuestAddress{list+4*i},32));
                if(resources){
                    const auto it=gui_.kmt_resource_handles.find(handle);
                    if(it==gui_.kmt_resource_handles.end() || it->second.device!=device)return finish(kmt_invalid);
                    const auto& resource=gui_.kmt_resources.at(it->second.object);
                    if(resource.allocation_ids.empty())return finish(kmt_invalid);
                    for(const auto id:resource.allocation_ids){
                        const auto b=resource.backings.find(id);
                        if(!add(id,b!=resource.backings.end()?b->second:nullptr))return finish(kmt_invalid);
                    }
                }else{
                    const auto it=gui_.kmt_allocations.find(handle);
                    if(it==gui_.kmt_allocations.end() || it->second.device!=device || !add(it->second.entry,it->second.backing))return finish(kmt_invalid);
                }
                if(output)results.push_back(result);
            }
            if(offer)offers.merge(batch);
            else{
                for(const auto& item:batch)offers.erase(item.first);
                for(std::size_t i=0;i<results.size();++i)memory.store(GuestAddress{output+4*i},32,results[i]);
                // 本機取回同步完成，呼叫端無須等待後續分頁工作。
                if(second)memory.store(GuestAddress{fence},64,0);
            }
            return finish(kmt_ok);
        }
        const bool residency=name=="NtGdiDdDDIQueryAllocationResidency";
        if(residency || name=="NtGdiDdDDIGetAllocationPriority" || name=="NtGdiDdDDISetAllocationPriority"){
            const auto device=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
            const auto resource=static_cast<std::uint32_t>(memory.load(GuestAddress{p+4},32));
            const auto list=memory.load(GuestAddress{p+8},bits);
            const auto count=memory.load(GuestAddress{p+8+unit},32);
            const auto buffer=memory.load(GuestAddress{p+8+2*unit},bits);
            if(!gui_.kmt_devices.contains(device) || !buffer)return finish(kmt_invalid);
            // 同一程序再次開啟資源時會產生新的 handle，優先權隨配置識別碼共用。
            struct Target { GuiState::KmtResource* resource; std::uint64_t entry; GuiState::KmtAllocation* standalone; };
            std::vector<Target> targets;
            if(resource){
                const auto handle=gui_.kmt_resource_handles.find(resource);
                if(list || count || handle==gui_.kmt_resource_handles.end() || handle->second.device!=device)return finish(kmt_invalid);
                auto& object=gui_.kmt_resources.at(handle->second.object);
                for(const auto entry:object.allocation_ids)targets.push_back({&object,entry,nullptr});
                if(targets.empty())return finish(kmt_invalid);
            }else{
                if(!list || !count)return finish(kmt_invalid);
                memory.check(GuestAddress{list},count*4,Access::Read);
                for(std::uint64_t i=0;i<count;++i){
                    const auto it=gui_.kmt_allocations.find(static_cast<std::uint32_t>(memory.load(GuestAddress{list+i*4},32)));
                    if(it==gui_.kmt_allocations.end() || it->second.device!=device)return finish(kmt_invalid);
                    auto& allocation=it->second;
                    targets.push_back({allocation.resource?&gui_.kmt_resources.at(allocation.resource):nullptr,allocation.entry,&allocation});
                }
            }
            const bool set=name=="NtGdiDdDDISetAllocationPriority";
            const auto values=resource?1:count;
            memory.check(GuestAddress{buffer},values*4,set?Access::Read:Access::Write);
            if(residency){
                std::uint32_t worst=0;
                for(std::size_t i=0;i<targets.size();++i){
                    const auto& target=targets[i];
                    const GuiState::KmtBacking* backing=nullptr;
                    if(target.standalone)backing=target.standalone->backing.get();
                    else if(auto it=target.resource->backings.find(target.entry);it!=target.resource->backings.end())backing=it->second.get();
                    const auto pages=resident_pages(gui_,target.entry,backing);
                    const auto status=pages && pages->metal && backing && backing->placement.aperture?1U:
                                      (pages || (backing && backed(*backing)))?2U:3U;
                    if(resource)worst=std::max(worst,status);
                    else memory.store(GuestAddress{buffer+i*4},32,status);
                }
                if(resource)memory.store(GuestAddress{buffer},32,worst);
                return finish(kmt_ok);
            }
            for(std::size_t i=0;i<(set?targets.size():values);++i){
                const auto& target=targets[i];
                const GuestAddress address{buffer+(resource?0:i*4)};
                if(set){
                    const auto priority=static_cast<std::uint32_t>(memory.load(address,32));
                    if(target.resource)target.resource->priorities[target.entry]=priority;
                    else target.standalone->priority=priority;
                }else if(target.resource){
                    const auto it=target.resource->priorities.find(target.entry);
                    memory.store(address,32,it==target.resource->priorities.end()?0x78000000U:it->second);
                }else memory.store(address,32,target.standalone->priority);
            }
            return finish(kmt_ok);
        }
        if(name=="D3DKMTDestroyDevice"){
            const auto device=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
            if(!gui_.kmt_devices.contains(device))return finish(kmt_invalid);
            kmt_cancel_redirected_presents(device);
            std::set<std::uint64_t> resources;
            for(const auto& [handle,owner]:gui_.kmt_resource_handles)
                if(owner.device==device)resources.insert(owner.object);
            std::erase_if(gui_.kmt_resource_handles,[&](const auto& item){return item.second.device==device;});
            std::erase_if(gui_.kmt_allocations,[&](const auto& item){
                if(item.second.device!=device)return false;
                unmap_locked_sections(item.second);return true;
            });
            for(const auto object:resources)release_resource(object);
            if(gui_.kmt_vidpn_owner==device){
                std::uint32_t previous{};
                vidpn_ownership(gui_,processes_ && runtime_.network.external_io?mapping_session():std::string{},process_id(),process_id(),device,0,previous);
            }
            std::erase_if(gui_.kmt_paging_queues,[&](const auto& item){
                if(item.second.device!=device)return false;
                close_queue(item.second);return true;
            });
            for(const auto& [id,context]:gui_.kmt_devices.at(device).contexts){kmt_cancel_queue(id);close_context(id,context);}
            for(auto it=gui_.kmt_sync_handles.begin();it!=gui_.kmt_sync_handles.end();){
                const auto [handle,object]=*it++;
                const auto& sync=gui_.kmt_sync_objects.at(object);
                if(!sync.queue_owned && sync.handle_device(handle)==device)kmt_close_sync_handle(memory,handle);
            }
            kmt_present_data::erase_refresh_targets(dxcore_,gui_.kmt_devices.at(device).adapter,device);
            kmt_device_removal::declare(dxcore_,device,false);
            if(auto* registrations=kmt_trim::get(dxcore_))
                std::erase_if(*registrations,[&](const auto& item){return item.second->device==device;});
            gui_.kmt_devices.erase(device);
            if(gui_.kmt_devices.empty())publish_kmt_adapter_presence(false);
            return finish(kmt_ok);
        }
        if(name=="D3DKMTOpenSyncObjectFromNtHandle" || name=="D3DKMTOpenSyncObjectFromNtHandle2"){
            // 1 版 {hNtHandle, hSyncObject}；2 版 {hNtHandle, hDevice, Flags, hSyncObject, MonitoredFence{CPU 位址, GPU 位址, EngineAffinity}}。
            const bool second=name.ends_with('2');const auto blob=read_share(state,memory,memory.load(GuestAddress{p},bits));
            if(!blob || !(blob->flags&4U) || blob->pid!=process_id() || !gui_.kmt_sync_objects.contains(blob->sync) || gui_.kmt_sync_objects.at(blob->sync).closed)return finish(kmt_invalid);
            const auto target=second?static_cast<std::uint32_t>(memory.load(GuestAddress{p+unit},32)):0U;
            if(second && !gui_.kmt_devices.contains(target))return finish(kmt_invalid);
            const auto output=p+(second?unit+8:unit);
            memory.check(GuestAddress{output},4,Access::Write);
            if(second){
                const auto fence=p+(x86_?16U:24U);
                if(gui_.kmt_sync_objects.at(blob->sync).type==5 && memory.load(GuestAddress{fence+16},32)>1)return finish(kmt_invalid);
                memory.check(GuestAddress{fence},16,Access::Write);
            }
            const auto handle=kmt_open_sync_handle(blob->sync,target);
            memory.store(GuestAddress{output},32,handle);
            if(second){const auto& sync=gui_.kmt_sync_objects.at(blob->sync);const auto fence=p+(x86_?16U:24U);
                memory.store(GuestAddress{fence},bits,sync.type==5?sync.cpu_address:0);memory.store(GuestAddress{fence+8},64,sync.gpu_address);}
            return finish(kmt_ok);
        }
        if(name=="D3DKMTOpenKeyedMutexFromNtHandle"){
            // {hNtHandle, hKeyedMutex（輸出）, pPrivateRuntimeData, PrivateRuntimeDataSize}。
            const auto blob=read_share(state,memory,memory.load(GuestAddress{p},bits));
            if(!blob || !(blob->flags&2U) || blob->pid!=process_id() || !gui_.kmt_mutexes.contains(blob->mutex))return finish(kmt_invalid);
            auto& initial=gui_.kmt_mutexes.at(blob->mutex).private_data;
            const auto buffer=memory.load(GuestAddress{p+2*unit},bits),size=memory.load(GuestAddress{p+3*unit},32);
            if(size>65536 || (size && !buffer))return finish(kmt_invalid);
            if(gui_.kmt_sync_handles.size()+gui_.kmt_mutex_handles.size()>=4096)return finish(kmt_no_memory);
            memory.check(GuestAddress{p+unit},4,Access::Write);
            if(initial.empty() && size)initial=read_private(memory,buffer,size);
            const auto handle=new_handle();gui_.kmt_mutex_handles.emplace(handle,blob->mutex);memory.store(GuestAddress{p+unit},32,handle);return finish(kmt_ok);
        }
        if(name=="D3DKMTGetSharedResourceAdapterLuid"){
            const auto global=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
            const auto nt=memory.load(GuestAddress{p+unit},bits);
            if(bool(global)==bool(nt))return finish(kmt_invalid);
            if(global){
                if(!gui_.kmt_resource_shared.contains(global) && !find_primary(global))return finish(kmt_invalid);
                if(const auto shared=gui_.kmt_resource_shared.find(global);shared!=gui_.kmt_resource_shared.end())
                    if(const auto status=kmt_shared_access(policy_directory(),resource_identity(shared->second),self_identity()))return finish(status);
            }else{
                const auto blob=read_share(state,memory,nt);
                if(!blob || !(blob->flags&1U) || !blob->resource)return finish(kmt_invalid);
                if(const auto status=access_blob(*blob))return finish(status);
            }
            memory.store(GuestAddress{p+2*unit},64,display_identity::adapter_luid);
            return finish(kmt_ok);
        }
        if(name=="D3DKMTQueryResourceInfoFromNtHandle"){
            // {hDevice, hNtHandle, pPrivateRuntimeData, PrivateRuntimeDataSize, TotalPrivateDriverDataSize, ResourcePrivateDriverDataSize, NumAllocations}。
            if(!gui_.kmt_devices.contains(static_cast<std::uint32_t>(memory.load(GuestAddress{p},32))))return finish(kmt_invalid);
            const auto blob=read_share(state,memory,memory.load(GuestAddress{p+unit},bits));if(!blob || !(blob->flags&1U))return finish(kmt_invalid);
            if(const auto status=access_blob(*blob))return finish(status);
            const auto base=p+2*unit;const auto buffer=memory.load(GuestAddress{base},bits);
            if(buffer && !blob->runtime.empty()){if(memory.load(GuestAddress{base+unit},32)<blob->runtime.size())return finish(kmt_too_small);memory.write(GuestAddress{buffer},blob->runtime);}
            const auto total=std::accumulate(blob->allocations.begin(),blob->allocations.end(),std::uint64_t{},[](auto sum,const auto& item){return sum+item.size();});
            memory.store(GuestAddress{base+unit},32,blob->runtime.size());memory.store(GuestAddress{base+unit+4},32,total);memory.store(GuestAddress{base+unit+8},32,blob->driver.size());memory.store(GuestAddress{base+unit+12},32,blob->allocations.size());
            return finish(kmt_ok);
        }
        if(name=="D3DKMTOpenResourceFromNtHandle"){
        // 開啟資源，並一併開啟同時共用的 keyed mutex 與同步物件（只在建立它們的程序內）。
        const auto device=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));if(!gui_.kmt_devices.contains(device))return finish(kmt_invalid);
        const auto blob=read_share(state,memory,memory.load(GuestAddress{p+unit},bits));if(!blob)return finish(kmt_invalid);
        if(const auto status=access_blob(*blob))return finish(status);
        const auto object=blob_resource(*blob);if(!object)return finish(kmt_invalid);
        const OpenFields fields=x86_?OpenFields{8,12,20,16,28,24,36,32,40,true}:OpenFields{16,24,40,32,56,48,72,64,80,true};
        if(const auto status=open_resource(device,*object,fields,p)){release_resource(*object);return finish(status);}
        const auto mutex_at=p+(x86_?44U:84U),sync_at=p+(x86_?56U:100U);std::uint32_t mutex_handle=0,sync_handle=0;
        if((blob->flags&2U) && blob->pid==process_id() && gui_.kmt_mutexes.contains(blob->mutex)){
            const auto& data=gui_.kmt_mutexes.at(blob->mutex).private_data;const auto buffer=memory.load(GuestAddress{p+(x86_?48U:88U)},bits);
            if(!data.empty() && buffer && memory.load(GuestAddress{p+(x86_?52U:96U)},32)>=data.size())memory.write(GuestAddress{buffer},data);
            mutex_handle=new_handle();gui_.kmt_mutex_handles.emplace(mutex_handle,blob->mutex);
        }
        if((blob->flags&4U) && blob->pid==process_id() && gui_.kmt_sync_objects.contains(blob->sync) && !gui_.kmt_sync_objects.at(blob->sync).closed)sync_handle=kmt_open_sync_handle(blob->sync,device);
        memory.store(GuestAddress{mutex_at},32,mutex_handle);memory.store(GuestAddress{sync_at},32,sync_handle);return finish(kmt_ok);
        }
        if(name.starts_with("D3DKMTCreateAllocation")){
            // {hDevice, hResource（輸入／輸出）, hGlobalShare（輸出）, 執行階段資料, 大小, 資源驅動資料（或標準配置描述）, 大小, 配置數, 配置資訊陣列, Flags, hPrivateRuntimeResourceHandle}。
            // Flags：CreateResource（bit 0）、CreateShared（bit 1）、ExistingSysMem（bit 5）、NtSecuritySharing（bit 6，改由 ShareObjects 取得 NT handle）、StandardAllocation（bit 16）。
            const bool second=name.ends_with('2');const auto device=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
            const auto at=[&](unsigned x86_offset,unsigned x64_offset){return p+(x86_?x86_offset:x64_offset);};
            const auto flags=static_cast<std::uint32_t>(memory.load(GuestAddress{at(36,56)},32));const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{at(28,44)},32));
            const auto info=memory.load(GuestAddress{at(32,48)},bits);auto resource_handle=static_cast<std::uint32_t>(memory.load(GuestAddress{p+4},32));
            const bool create_resource=flags&1U,shared=flags&2U,system_memory=flags&0x20U,nt_sharing=flags&0x40U,standard=flags&0x10000U;
            if(!gui_.kmt_devices.contains(device) || !count || count>4096 || !info || (shared && !create_resource) || (create_resource && resource_handle))return finish(kmt_invalid);
            // ICD 開啟現有 primary：CreateResource | CreateShared 會讀入 hGlobalShare。
            const auto incoming=static_cast<std::uint32_t>(memory.load(GuestAddress{p+8},32));
            std::shared_ptr<KmtPrimarySurface> primary;
            if(create_resource && shared && (incoming>>28)==0xd){
                if(flags!=3 || count!=1 || memory.load(GuestAddress{info+unit},bits) || !(primary=find_primary(incoming)))return finish(kmt_invalid);
            }
            std::uint64_t object=0;
            if(resource_handle){const auto found=gui_.kmt_resource_handles.find(resource_handle);if(found==gui_.kmt_resource_handles.end() || found->second.device!=device)return finish(kmt_invalid);object=found->second.object;}
            const auto stride=second?(x86_?56U:96U):(x86_?24U:40U);
            std::vector<std::vector<std::uint8_t>> data;data.reserve(count);
            std::vector<std::uint32_t> priorities(count,0x78000000U);
            std::vector<std::shared_ptr<GuiState::KmtBacking>> backings(count);
            std::uint32_t private_format{};
            if(gui_.kmt_vidpn_owner==device && runtime_.network.external_io)
                (void)vidpn_private_format(mapping_session(),process_id(),device,{},private_format);
            std::uint64_t standard_size=0;
            if(standard){
                const auto description=memory.load(GuestAddress{at(20,32)},bits);
                if(!description)return finish(kmt_invalid);
                if(memory.load(GuestAddress{description},32)==1){ // D3DKMT_STANDARDALLOCATIONTYPE_EXISTINGHEAP
                    standard_size=memory.load(GuestAddress{description+unit},bits);
                    if(count!=1 || !standard_size || memory.load(GuestAddress{description+2*unit},32))return finish(kmt_invalid);
                }
            }
            for(std::uint32_t i=0;i<count;++i){const auto entry=info+i*stride;
                const auto backing=memory.load(GuestAddress{entry+unit},bits);
                GuiState::KmtBacking storage;
                if(primary){
                    storage.section=retain_kmt_primary_mapping(primary);
                    storage.size=primary->length;
                }else if(flags&0x20000U){
                    if(!second || !(storage.section=retain_mapping_object(backing,storage.size)))return finish(kmt_invalid);
                }else{
                    if((system_memory && !backing) || (backing && !memory.mapped(GuestAddress{backing})))return finish(kmt_invalid);
                    storage.address=backing;
                    if(backing){
                        const auto region=runtime_.virtual_regions.upper_bound(backing);
                        if(const auto view=mapping_view_info(backing))storage.size=view->size-(backing-view->base);
                        else if(region!=runtime_.virtual_regions.begin() && backing-std::prev(region)->first<std::prev(region)->second.size)
                            storage.size=std::prev(region)->second.size-(backing-std::prev(region)->first);
                        else if(const auto mapped=memory.query(GuestAddress{backing}))storage.size=mapped->size-(backing-mapped->base.value);
                    }
                }
                if(standard_size){
                    if(standard_size>storage.size)return finish(kmt_invalid);
                    storage.size=standard_size;
                }
                if(storage.address || storage.section){
                    backings[i]={new GuiState::KmtBacking(std::move(storage)),KmtDisplayBacking{private_format}};
                }
                if(second && (memory.load(GuestAddress{entry+(x86_?20U:32U)},32)&4U))
                    priorities[i]=static_cast<std::uint32_t>(memory.load(GuestAddress{entry+(x86_?32U:48U)},32));
                data.push_back(read_private(memory,memory.load(GuestAddress{entry+2*unit},bits),memory.load(GuestAddress{entry+3*unit},32)));}
            memory.check(GuestAddress{p+4},8,Access::Write);
            for(std::uint32_t i=0;i<count;++i){
                const auto entry=info+i*stride;
                memory.check(GuestAddress{entry},4,Access::Write);
                if(second)memory.check(GuestAddress{entry+(x86_?24U:40U)},8,Access::Write);
            }
            // 加入已固定的資源時，先鎖定整批新頁，成功後才發布配置 handle。
            if(object && has_resource_pins(object)){
                for(const auto& storage:backings){
                    std::shared_ptr<const KmtResidentPages> pages;
                    if(const auto status=acquire_pages(0,storage,pages))return finish(status);
                    storage->resource_pin=std::move(pages);
                }
            }
            if(create_resource){
                GuiState::KmtResource resource;resource.shared=shared;resource.runtime_data=read_private(memory,memory.load(GuestAddress{at(12,16)},bits),memory.load(GuestAddress{at(16,24)},32));
                if(!standard)resource.driver_data=read_private(memory,memory.load(GuestAddress{at(20,32)},bits),memory.load(GuestAddress{at(24,40)},32));
                object=gui_.next_kmt_object++;gui_.kmt_resources.emplace(object,std::move(resource));
                resource_handle=new_handle();gui_.kmt_resource_handles.emplace(resource_handle,GuiState::KmtResourceHandle{device,0,object});
            }
            std::uint32_t share=0;
            if(primary)share=primary->share;
            else if(shared && !nt_sharing){share=new_handle();gui_.kmt_resource_shared.emplace(share,object);}
            for(std::uint32_t i=0;i<count;++i){
                const auto handle=new_handle();const auto entry=gui_.next_kmt_object++;
                gui_.kmt_allocations.emplace(handle,GuiState::KmtAllocation{device,object,data[i],entry,true,priorities[i],backings[i]});
                if(object){auto& resource=gui_.kmt_resources.at(object);resource.allocations.push_back(data[i]);resource.allocation_ids.push_back(entry);
                    if(backings[i])resource.backings.emplace(entry,std::move(backings[i]));
                    if(priorities[i]!=0x78000000U)resource.priorities.emplace(entry,priorities[i]);}
                memory.store(GuestAddress{info+i*stride},32,handle);
                if(second)memory.store(GuestAddress{info+i*stride+(x86_?24U:40U)},64,0);
            }
            memory.store(GuestAddress{p+4},32,resource_handle);memory.store(GuestAddress{p+8},32,share);return finish(kmt_ok);
        }
        if(name.starts_with("D3DKMTDestroyAllocation")){
            // {hDevice, hResource, phAllocationList, AllocationCount[, Flags]}：先銷毀列出的配置，有 hResource 時再關閉該資源 handle。
            const auto device=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32)),resource_handle=static_cast<std::uint32_t>(memory.load(GuestAddress{p+4},32));
            const std::uint64_t list=memory.load(GuestAddress{p+8},bits);const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{p+8+unit},32));
            if(!gui_.kmt_devices.contains(device) || (count && !list) || (!count && !resource_handle))return finish(kmt_invalid);
            const auto resource_it=gui_.kmt_resource_handles.find(resource_handle);
            if(resource_handle && (resource_it==gui_.kmt_resource_handles.end() || resource_it->second.device!=device))return finish(kmt_invalid);
            for(std::uint32_t i=0;i<count;++i){const auto found=gui_.kmt_allocations.find(static_cast<std::uint32_t>(memory.load(GuestAddress{list+i*4},32)));
                if(found==gui_.kmt_allocations.end() || found->second.device!=device)return finish(kmt_invalid);}
            for(std::uint32_t i=0;i<count;++i){
                const auto found=gui_.kmt_allocations.find(static_cast<std::uint32_t>(memory.load(GuestAddress{list+i*4},32)));if(found==gui_.kmt_allocations.end())continue;
                if(found->second.owner && found->second.resource)if(const auto resource=gui_.kmt_resources.find(found->second.resource);resource!=gui_.kmt_resources.end()){
                    auto& ids=resource->second.allocation_ids;if(const auto at=std::find(ids.begin(),ids.end(),found->second.entry);at!=ids.end()){
                        if(const auto b=resource->second.backings.find(*at);b!=resource->second.backings.end()){
                            b->second->resource_pin.reset();
                            resource->second.backings.erase(b);
                        }
                        resource->second.priorities.erase(*at);
                        resource->second.allocations.erase(resource->second.allocations.begin()+(at-ids.begin()));ids.erase(at);}}
                unmap_locked_sections(found->second);gui_.kmt_allocations.erase(found);
            }
            if(resource_handle){
                const auto object=resource_it->second.object;gui_.kmt_resource_handles.erase(resource_it);release_resource(object);
            }
            auto& offers=gui_.kmt_devices.at(device).offers;
            auto& resident=gui_.kmt_devices.at(device).residency;
            if(!offers.empty() || !resident.empty()){
                std::set<std::uint64_t> live;
                for(const auto& [handle,allocation]:gui_.kmt_allocations)
                    if(allocation.device==device)live.insert(allocation.entry);
                for(const auto& [handle,local]:gui_.kmt_resource_handles)
                    if(local.device==device){
                        const auto& ids=gui_.kmt_resources.at(local.object).allocation_ids;
                        live.insert(ids.begin(),ids.end());
                    }
                std::erase_if(offers,[&](const auto& pair){return !live.contains(pair.first);});
                std::erase_if(resident,[&](const auto& pair){return !live.contains(pair.first);});
            }
            return finish(kmt_ok);
        }
        if(name=="D3DKMTGetRuntimeData" || name=="D3DKMTQueryResourceInfo"){
            // 兩種查詢讀同一份共用資源快照。配接器版本只複製內容，裝置版本另回傳尺寸及配置數。
            const bool adapter_query=name=="D3DKMTGetRuntimeData";
            try{
                const auto owner=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
                const auto global=static_cast<std::uint32_t>(memory.load(GuestAddress{p+4},32));
                const auto shared=gui_.kmt_resource_shared.find(global);
                if(!(adapter_query?gui_.kmt_adapters.contains(owner):gui_.kmt_devices.contains(owner)))return finish(kmt_invalid);
                GuiState::KmtResource primary;
                if(shared==gui_.kmt_resource_shared.end()){
                    if(!find_primary(global))return finish(kmt_invalid);
                    primary.allocations.resize(1);
                }else if(const auto status=kmt_shared_access(policy_directory(),resource_identity(shared->second),self_identity()))return finish(status);
                const auto& resource=shared==gui_.kmt_resource_shared.end()?primary:gui_.kmt_resources.at(shared->second);
                const auto buffer=memory.load(GuestAddress{p+8},bits),sizes=p+8+unit;
                const auto capacity=memory.load(GuestAddress{sizes},32);
                if(adapter_query && !buffer && (capacity || !resource.runtime_data.empty()))return finish(kmt_invalid);
                if(buffer && capacity<resource.runtime_data.size())return finish(kmt_too_small);
                if(!adapter_query)memory.check(GuestAddress{sizes},16,Access::Write);
                if(buffer && !resource.runtime_data.empty()){
                    memory.check(GuestAddress{buffer},resource.runtime_data.size(),Access::Write);
                    memory.write(GuestAddress{buffer},resource.runtime_data);
                }
                if(!adapter_query){
                    const auto total=std::accumulate(resource.allocations.begin(),resource.allocations.end(),std::uint64_t{},[](auto sum,const auto& item){return sum+item.size();});
                    memory.store(GuestAddress{sizes},32,resource.runtime_data.size());
                    memory.store(GuestAddress{sizes+4},32,total);
                    memory.store(GuestAddress{sizes+8},32,resource.driver_data.size());
                    memory.store(GuestAddress{sizes+12},32,resource.allocations.size());
                }
                return finish(kmt_ok);
            }catch(const MemoryFault&){return finish(0xc0000005U);}
        }
        if(name=="D3DKMTOpenResource" || name=="D3DKMTOpenResource2"){
            // {hDevice, hGlobalShare, NumAllocations, 開啟配置資訊陣列, 執行階段資料, 大小, 資源驅動資料, 大小, 總驅動資料緩衝區, 大小, hResource（輸出）}。
            const auto device=static_cast<std::uint32_t>(memory.load(GuestAddress{p},32));
            if(!gui_.kmt_devices.contains(device))return finish(kmt_invalid);
            const auto share=static_cast<std::uint32_t>(memory.load(GuestAddress{p+4},32));
            const auto shared=gui_.kmt_resource_shared.find(share);
            const bool second=name.ends_with('2');
            const OpenFields fields=x86_?OpenFields{8,12,16,20,24,28,32,36,40,second}:OpenFields{8,16,24,32,40,48,56,64,68,second};
            if(shared!=gui_.kmt_resource_shared.end()){
                if(const auto status=kmt_shared_access(policy_directory(),resource_identity(shared->second),self_identity()))return finish(status);
                return finish(open_resource(device,shared->second,fields,p));
            }
            const auto surface=find_primary(share);
            if(!surface)return finish(kmt_invalid);
            auto backing=std::make_shared<GuiState::KmtBacking>();
            backing->size=surface->length;
            backing->section=retain_kmt_primary_mapping(surface);
            GuiState::KmtResource primary;
            primary.shared=true;
            primary.allocations.resize(1);
            const auto entry=gui_.next_kmt_object++;
            primary.allocation_ids.push_back(entry);
            primary.backings.emplace(entry,std::move(backing));
            return finish(open_resource(device,0,fields,p,&primary));
        }
        if(name=="D3DKMTEscape" || name=="NtGdiDdDDIEscape")try{
            const auto word=[&](unsigned offset){return static_cast<std::uint32_t>(memory.load(GuestAddress{p+offset},32));};
            const auto adapter=word(0),device=word(4),type=word(8),flags=word(12);
            const auto data=memory.load(GuestAddress{p+16},bits);
            const auto size=word(16+unit),context=word(20+unit);
            const auto owner=gui_.kmt_devices.find(device);
            if(!gui_.kmt_adapters.contains(adapter) || (device && owner==gui_.kmt_devices.end()) ||
               (context && (!device || !owner->second.contexts.contains(context))) || (size && !data))
                return finish(kmt_invalid);
            if(flags&~0xefU)return finish(kmt_invalid); // D3DDDI_ESCAPEFLAGS 的保留位元。
            if(flags&~0x9U)return finish(kmt_not_supported);
            if(type==1){ // VIDMM：GetBudget 回報超出本機顯示記憶體預算、需要修剪的位元組數。
                if(size<4)return finish(kmt_invalid);
                if(memory.load(GuestAddress{data},32)!=11)return finish(kmt_not_supported);
                if(size<16)return finish(kmt_invalid);
                const auto budget=gpu_memory_budget(true);
                memory.store(GuestAddress{data+8},64,budget.usage-std::min(budget.usage,budget.budget));
                return finish(kmt_ok);
            }
            if(type==40){ // QUERY_PHYSICAL_ADAPTER 與其新版結構。虛擬配接器的工作共用節點 0。
                if((size!=12 && size!=16) || memory.load(GuestAddress{data},32)!=0)return finish(kmt_invalid);
                memory.check(GuestAddress{data+4},size-4,Access::Write);
                memory.store(GuestAddress{data+4},32,1);
                memory.store(GuestAddress{data+8},32,0);
                if(size==16)memory.store(GuestAddress{data+12},32,0);
                return finish(kmt_ok);
            }
            return finish(kmt_not_supported);
        }catch(const MemoryFault&){return finish(0xc0000005U);}
    }catch(const std::invalid_argument&){return finish(kmt_invalid);}
    catch(const MemoryFault&){return finish(0xc0000005U);}
    catch(const std::bad_alloc&){return finish(kmt_no_memory);}
    catch(const std::system_error&){return finish(0xc0000185U);}
    return std::nullopt;
}
}
