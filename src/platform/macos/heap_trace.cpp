// 診斷（X64ARM_TRACE_HEAP=<秒>）：程序啟動滿指定秒數時，依配置呼叫堆疊彙整仍存活的 malloc 區塊（64 KiB 以上只計髒頁）與各類區域的髒頁，寫入
// $TMPDIR/x64arm-heap-<pid>.txt。位址已扣除載入位移，可直接以 atos 對照執行檔。沒有設定時不掛任何勾點。
// 另記錄小型配置（未滿 32 KiB）存活總量最高時各呼叫點的用量：峰值與現在的差額就是留下零碎頁的暫時配置（@peak 行）。
// 執行期間在同一目錄建立 x64arm-heap-<pid>.go，會在一秒內另寫一份 x64arm-heap-<pid>-<序號>.txt（只含存活配置與區域），追蹤繼續進行；
// 兩份相減就是這段期間留下的配置。
// 不需要系統的除錯授權；勾點內只用固定的匿名映射，不呼叫 malloc。
#include <IOSurface/IOSurfaceRef.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <mach/vm_page_size.h>
#include <malloc/malloc.h>
#include <os/lock.h>
#include <pthread.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

extern "C" void (*malloc_logger)(std::uint32_t type,std::uintptr_t zone,std::uintptr_t second,std::uintptr_t third,std::uintptr_t result,std::uint32_t skip);

namespace {
constexpr int trace_tag=VM_MAKE_TAG(VM_MEMORY_APPLICATION_SPECIFIC_16);
constexpr std::size_t depth=48,site_slots=std::size_t{1}<<19,block_slots=std::size_t{1}<<23;
struct Site {std::uint64_t hash,bytes,count,small,peak,total,pooled;std::array<std::uintptr_t,depth> frames;};
struct Block {std::uintptr_t address;std::uint32_t site,size;};
Site* sites;
Block* blocks;
std::uint64_t dropped,small_live,small_peak,total_live,total_peak;
os_unfair_lock lock=OS_UNFAIR_LOCK_INIT;
unsigned delay;

// 配置與釋放的唯一記帳處；總量每多 1 MiB 才複製一次各呼叫點的用量。
void account(std::uint32_t site,std::uint32_t size,bool add){
    auto& at=sites[site];const auto bytes=std::uint64_t{size}<<4;const bool small=size<2048;
    // 超過 2 MiB 的巨塊由配置器直接向系統要、用完就還，不留在可重用的區段裡，因此不計入總量高峰。
    const auto pooled=size<=(2U<<16)?bytes:0;
    if(!add){at.bytes-=bytes;--at.count;total_live-=pooled;at.pooled-=pooled;if(small){at.small-=bytes;small_live-=bytes;}return;}
    at.bytes+=bytes;++at.count;total_live+=pooled;at.pooled+=pooled;
    if(total_live>=total_peak+(std::uint64_t{1}<<20)){total_peak=total_live;for(std::size_t n=0;n<site_slots;++n)sites[n].total=sites[n].pooled;}
    if(!small)return;
    at.small+=bytes;small_live+=bytes;
    if(small_live<small_peak+(std::uint64_t{1}<<20))return;
    small_peak=small_live;for(std::size_t n=0;n<site_slots;++n)sites[n].peak=sites[n].small;
}
std::size_t block_index(std::uintptr_t address){return (address>>4)*UINT64_C(0x9e3779b97f4a7c15)>>(64-23);}
void insert(std::uintptr_t address,std::uint64_t size,std::uint32_t site){
    auto at=block_index(address);
    for(std::size_t probe=0;probe<4096;++probe,at=(at+1)&(block_slots-1))if(!blocks[at].address || blocks[at].address==address){
        if(blocks[at].address)account(blocks[at].site,blocks[at].size,false);
        blocks[at]={address,site,static_cast<std::uint32_t>((size+15)>>4)};
        account(site,blocks[at].size,true);return;
    }
    ++dropped;
}
void erase(std::uintptr_t address){
    auto at=block_index(address);
    for(;blocks[at].address!=address;at=(at+1)&(block_slots-1))if(!blocks[at].address)return;
    account(blocks[at].site,blocks[at].size,false);
    for(auto next=(at+1)&(block_slots-1);blocks[next].address;next=(next+1)&(block_slots-1)){
        const auto home=block_index(blocks[next].address);
        if(((next-home)&(block_slots-1))>=((next-at)&(block_slots-1))){blocks[at]=blocks[next];at=next;}
    }
    blocks[at]={};
}
std::uint32_t site_of(const std::array<std::uintptr_t,depth>& frames){
    std::uint64_t hash=0x9e3779b97f4a7c15ULL;for(const auto pc:frames)hash=(hash^pc)*0x100000001b3ULL;
    hash|=1;
    // 第 0 格保留給表滿後的配置（輸出時沒有堆疊），不可算到其他呼叫點頭上。
    auto at=hash&(site_slots-1);
    for(std::size_t probe=0;probe<4096;++probe,at=(at+1)&(site_slots-1)){
        if(!at)continue;
        if(!sites[at].hash){sites[at].hash=hash;sites[at].frames=frames;return static_cast<std::uint32_t>(at);}
        if(sites[at].hash==hash)return static_cast<std::uint32_t>(at);
    }
    return 0;
}
__attribute__((noinline)) void record(std::uint32_t type,std::uintptr_t,std::uintptr_t second,std::uintptr_t third,std::uintptr_t result,std::uint32_t){
    const bool allocates=(type&2)!=0,frees=(type&4)!=0;
    std::array<std::uintptr_t,depth> frames{};
    if(allocates && result){
        const auto thread=pthread_self();
        const auto top=reinterpret_cast<std::uintptr_t>(pthread_get_stackaddr_np(thread)),low=top-pthread_get_stacksize_np(thread);
        auto* frame=static_cast<std::uintptr_t*>(__builtin_frame_address(0));
        for(auto& pc:frames){
            const auto address=reinterpret_cast<std::uintptr_t>(frame);
            if(address<low || address+16>top || (address&15))break;
            pc=frame[1]&UINT64_C(0x7fffffffff);
            auto* next=reinterpret_cast<std::uintptr_t*>(frame[0]);if(next<=frame)break;frame=next;
        }
    }
    os_unfair_lock_lock(&lock);
    if(frees && second)erase(second);
    if(allocates && result)insert(result,frees?third:second,site_of(frames));
    os_unfair_lock_unlock(&lock);
}
// 大塊配置只有寫過的頁才占用實體記憶體：回傳髒頁與已壓縮頁的位元組數。
std::uint64_t dirty_bytes(std::uintptr_t address,std::uint64_t size){
    std::uint64_t pages=0;
    for(auto at=address&~(vm_page_size-1);at<address+size;){
        std::array<int,1024> state{};
        const auto wanted=std::min<std::uint64_t>((address+size-at+vm_page_size-1)/vm_page_size,state.size());
        mach_vm_size_t count=wanted;
        if(mach_vm_page_range_query(mach_task_self(),at,wanted*vm_page_size,reinterpret_cast<mach_vm_address_t>(state.data()),&count)!=KERN_SUCCESS || !count)return size;
        for(std::size_t n=0;n<count;++n)pages+=(state[n]&(VM_PAGE_QUERY_PAGE_DIRTY|VM_PAGE_QUERY_PAGE_PAGED_OUT))!=0;
        at+=count*vm_page_size;
    }
    return std::min<std::uint64_t>(size,pages*vm_page_size);
}
// 全程序的實體占用依記憶體物件彙整：同一份記憶體可有多個映射（資料視窗與原生 MMU 視窗），依物件與位移去重後
// 各頁只計一次。列出占用最大的物件；malloc 以外的占用由此判讀。
bool zero_page(mach_vm_address_t address){
    alignas(16) static std::array<std::uint64_t,2048> copy;mach_vm_size_t size=0;
    if(vm_page_size>sizeof copy || mach_vm_read_overwrite(mach_task_self(),address,vm_page_size,reinterpret_cast<mach_vm_address_t>(copy.data()),&size)!=KERN_SUCCESS || size!=vm_page_size)return false;
    return std::all_of(copy.begin(),copy.begin()+static_cast<std::ptrdiff_t>(size/8),[](auto value){return value==0;});
}
void regions(std::FILE* out,bool zeros){
    struct Region {std::uint64_t object,offset,address,size;std::uint32_t tag,share;std::uint8_t protection,file;std::uint64_t dirty,paged,clean,zero,lone;};
    constexpr std::size_t capacity=std::size_t{1}<<18;
    auto* rows=static_cast<Region*>(::mmap(nullptr,capacity*sizeof(Region),PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,trace_tag,0));
    if(rows==MAP_FAILED)return;
    std::size_t used=0;mach_vm_address_t address=0;natural_t level=0;
    while(used<capacity){
        mach_vm_size_t size=0;vm_region_submap_info_data_64_t info{};mach_msg_type_number_t count=VM_REGION_SUBMAP_INFO_COUNT_64;
        if(mach_vm_region_recurse(mach_task_self(),&address,&size,&level,reinterpret_cast<vm_region_recurse_info_t>(&info),&count)!=KERN_SUCCESS)break;
        if(info.is_submap){++level;continue;}
        if(info.object_id_full || info.object_id)rows[used++]={info.object_id_full?info.object_id_full:info.object_id,info.offset,address,size,info.user_tag,info.share_mode,
            static_cast<std::uint8_t>(info.protection),static_cast<std::uint8_t>(info.external_pager!=0),0,0,0,0,0};
        address+=size;
    }
    std::sort(rows,rows+used,[](const Region& a,const Region& b){return a.object!=b.object?a.object<b.object:a.offset<b.offset;});
    // 客體頁平時同時映射在資料視窗與原生 MMU 視窗；客體解除提交後只剩資料視窗那一份。
    // 逐物件統計每頁有幾份映射，只剩一份又仍占實體頁的，就是客體已不使用卻沒有歸還的上限估計（lone）。
    constexpr std::size_t page_slots=std::size_t{1}<<24;
    auto* views=static_cast<std::int32_t*>(::mmap(nullptr,(page_slots+1)*4,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,trace_tag,0));
    if(views==MAP_FAILED){::munmap(rows,capacity*sizeof(Region));return;}
    std::uint64_t object=0,covered=0,origin=0,extent=0;std::array<int,2048> state;
    for(std::size_t n=0;n<used;++n){
        auto& row=rows[n];
        if(row.object!=object || !n){
            std::fill(views,views+extent+1,0);object=row.object;covered=0;origin=row.offset;extent=0;
            std::uint64_t last=origin;auto end=n;
            for(;end<used && rows[end].object==object;++end)last=std::max(last,rows[end].offset+rows[end].size);
            if(end-n>1 && (last-origin)/vm_page_size<page_slots){
                extent=(last-origin)/vm_page_size;
                for(auto m=n;m<end;++m){++views[(rows[m].offset-origin)/vm_page_size];--views[(rows[m].offset+rows[m].size-origin)/vm_page_size];}
                for(std::size_t k=1;k<extent;++k)views[k]+=views[k-1];
            }
        }
        const auto first=std::max(row.offset,covered),last=row.offset+row.size;
        for(auto at=first;at<last;){
            const auto wanted=std::min<std::uint64_t>((last-at+vm_page_size-1)/vm_page_size,state.size());mach_vm_size_t count=wanted;
            if(mach_vm_page_range_query(mach_task_self(),row.address+(at-row.offset),wanted*vm_page_size,reinterpret_cast<mach_vm_address_t>(state.data()),&count)!=KERN_SUCCESS || !count)break;
            for(std::size_t k=0;k<count;++k){
                if(state[k]&VM_PAGE_QUERY_PAGE_PAGED_OUT)row.paged+=vm_page_size;
                else if(state[k]&VM_PAGE_QUERY_PAGE_DIRTY)row.dirty+=vm_page_size;
                else if(state[k]&VM_PAGE_QUERY_PAGE_PRESENT)row.clean+=vm_page_size;
                if(extent && views[(at-origin)/vm_page_size+k]==1 && (state[k]&(VM_PAGE_QUERY_PAGE_DIRTY|VM_PAGE_QUERY_PAGE_PAGED_OUT)))row.lone+=vm_page_size;
                // 內容全為零的髒頁：客體已歸零或釋放後仍占著實體頁的上限估計。無讀取權的頁由核心拒絕複製，不計入。
                if(zeros && row.tag<=12 && !row.file && (state[k]&VM_PAGE_QUERY_PAGE_DIRTY))row.zero+=zero_page(row.address+(at-row.offset)+k*vm_page_size)?vm_page_size:0;
            }
            at+=count*vm_page_size;
        }
        covered=std::max(covered,last);
    }
    for(std::size_t n=0;n<used;++n)if(const auto& row=rows[n];row.dirty+row.paged+row.clean>=16384)
        std::fprintf(out,"@region %llx+%llx address=%llx size=%llu dirty=%llu paged=%llu clean=%llu zero=%llu lone=%llu tag=%u protection=%u share=%u file=%u\n",row.object,row.offset,row.address,
            row.size,row.dirty,row.paged,row.clean,row.zero,row.lone,row.tag,row.protection,row.share,row.file);
    ::munmap(views,(page_slots+1)*4);::munmap(rows,capacity*sizeof(Region));
}
// 配置器自己的髒頁中，沒有任何使用中區塊的整頁，以及部分使用的頁裡的空位。4 KiB 頁程序釋放的頁不會歸還系統，
// 這個數字就是曾經用過、現在閒置的量。逐區走訪由配置器的內省介面提供，走訪期間鎖住各區。
struct Ranges {vm_range_t* items;std::size_t count,capacity;};
kern_return_t read_local(task_t,vm_address_t address,vm_size_t,void** local){*local=reinterpret_cast<void*>(address);return KERN_SUCCESS;}
void collect(task_t,void* context,unsigned,vm_range_t* found,unsigned count){
    auto& ranges=*static_cast<Ranges*>(context);
    for(unsigned n=0;n<count && ranges.count<ranges.capacity;++n)ranges.items[ranges.count++]=found[n];
}
void malloc_pages(std::FILE* out){
    Ranges ranges{nullptr,0,std::size_t{1}<<23};
    ranges.items=static_cast<vm_range_t*>(::mmap(nullptr,ranges.capacity*sizeof(vm_range_t),PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,trace_tag,0));
    if(ranges.items==MAP_FAILED)return;
    vm_address_t* zones=nullptr;unsigned zone_count=0;
    if(malloc_get_all_zones(mach_task_self(),read_local,&zones,&zone_count)!=KERN_SUCCESS)return;
    for(unsigned n=0;n<zone_count;++n){
        auto* zone=reinterpret_cast<malloc_zone_t*>(zones[n]);if(!zone || !zone->introspect || !zone->introspect->enumerator)continue;
        const auto before=ranges.count;
        zone->introspect->force_lock(zone);
        const auto status=zone->introspect->enumerator(mach_task_self(),&ranges,MALLOC_PTR_IN_USE_RANGE_TYPE,zones[n],read_local,collect);
        zone->introspect->force_unlock(zone);
        std::uint64_t bytes=0;for(auto k=before;k<ranges.count;++k)bytes+=ranges.items[k].size;
        std::fprintf(out,"@zone name=%s status=%d blocks=%zu bytes=%llu\n",malloc_get_zone_name(zone)?malloc_get_zone_name(zone):"?",status,ranges.count-before,bytes);
    }
    std::sort(ranges.items,ranges.items+ranges.count,[](const auto& x,const auto& y){return x.address<y.address;});
    std::uint64_t dirty=0,empty=0,run16=0,partial=0,partial_free=0,used_bytes=0;std::size_t next=0;
    mach_vm_address_t address=0;natural_t level=0;std::array<int,1024> state;
    for(;;){
        mach_vm_size_t size=0;vm_region_submap_info_data_64_t info{};mach_msg_type_number_t count=VM_REGION_SUBMAP_INFO_COUNT_64;
        if(mach_vm_region_recurse(mach_task_self(),&address,&size,&level,reinterpret_cast<vm_region_recurse_info_t>(&info),&count)!=KERN_SUCCESS)break;
        if(info.is_submap){++level;continue;}
        const auto tag=info.user_tag;
        if((tag>=1 && tag<=12 && tag!=10) || tag==VM_MEMORY_MALLOC_MEDIUM){
            unsigned empty_in_group=0,seen_in_group=0;
            for(std::uint64_t at=address;at<address+size;){
                mach_vm_size_t got=std::min<std::uint64_t>((address+size-at)/vm_page_size,state.size());
                if(mach_vm_page_range_query(mach_task_self(),at,got*vm_page_size,reinterpret_cast<mach_vm_address_t>(state.data()),&got)!=KERN_SUCCESS || !got)break;
                for(std::size_t k=0;k<got;++k,at+=vm_page_size){
                    while(next<ranges.count && ranges.items[next].address+ranges.items[next].size<=at)++next;
                    std::uint64_t used=0;
                    for(auto m=next;m<ranges.count && ranges.items[m].address<at+vm_page_size;++m){
                        const auto low=std::max<std::uint64_t>(at,ranges.items[m].address),high=std::min<std::uint64_t>(at+vm_page_size,ranges.items[m].address+ranges.items[m].size);
                        if(high>low)used+=high-low;
                    }
                    const bool resident=(state[k]&(VM_PAGE_QUERY_PAGE_DIRTY|VM_PAGE_QUERY_PAGE_PAGED_OUT))!=0;
                    if(at%16384==0){if(seen_in_group && empty_in_group==16384/vm_page_size)run16+=16384;empty_in_group=seen_in_group=0;}
                    ++seen_in_group;if(!resident)continue;
                    dirty+=vm_page_size;used_bytes+=used;
                    if(!used){empty+=vm_page_size;++empty_in_group;}else if(used<vm_page_size){partial+=vm_page_size;partial_free+=vm_page_size-used;}
                }
            }
        }
        address+=size;
    }
    std::fprintf(out,"@malloc blocks=%zu dirty=%llu used=%llu empty_pages=%llu empty_16k=%llu partial_pages=%llu partial_free=%llu\n",ranges.count,dirty,used_bytes,empty,run16,partial,partial_free);
    ::munmap(ranges.items,ranges.capacity*sizeof(vm_range_t));
}
// 本程序持有的 IOSurface：名稱、尺寸與配置量，用來對照是哪一種圖層留下的緩衝。只列得出本程序已持有或全域的表面。
void surfaces(std::FILE* out){
    for(IOSurfaceID id=1;id<(1U<<17);++id){
        const auto surface=IOSurfaceLookup(id);if(!surface)continue;
        char name[96]="";
        if(const auto value=IOSurfaceCopyValue(surface,CFSTR("IOSurfaceName"))){
            if(CFGetTypeID(value)==CFStringGetTypeID())(void)CFStringGetCString(static_cast<CFStringRef>(value),name,sizeof name,kCFStringEncodingUTF8);
            CFRelease(value);
        }
        std::fprintf(out,"@surface id=%u width=%zu height=%zu row=%zu bytes=%zu format=%08x name=%s\n",id,IOSurfaceGetWidth(surface),IOSurfaceGetHeight(surface),
            IOSurfaceGetBytesPerRow(surface),IOSurfaceGetAllocSize(surface),static_cast<unsigned>(IOSurfaceGetPixelFormat(surface)),name);
        CFRelease(surface);
    }
}
const char* report_directory(){const auto* directory=std::getenv("X64ARM_TRACE_HEAP_DIR");if(!directory || !*directory)directory=std::getenv("TMPDIR");return directory && *directory?directory:"/tmp";}
void write_stack(std::FILE* out,const Site& site,std::uintptr_t slide){
    const auto* main_header=_dyld_get_image_header(0);
    for(const auto pc:site.frames)if(pc){
        Dl_info symbol{};
        if(::dladdr(reinterpret_cast<const void*>(pc),&symbol) && symbol.dli_fbase!=main_header){
            const char* image=symbol.dli_fname?symbol.dli_fname:"?";for(const auto* at=image;*at;++at)if(*at=='/')image=at+1;
            std::fprintf(out," %s`%s",image,symbol.dli_sname?symbol.dli_sname:"?");
        }else std::fprintf(out," 0x%llx",static_cast<unsigned long long>(pc-slide));
    }
    std::fputc('\n',out);
}
// 中途快照：持鎖期間只複製各呼叫點的存活量，輸出時追蹤照常進行（呼叫點的堆疊一旦登記就不再改變）。
void snapshot(unsigned sequence){
    struct Row {std::uint64_t bytes,count;};
    auto* rows=static_cast<Row*>(::mmap(nullptr,site_slots*sizeof(Row),PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,trace_tag,0));
    if(rows==MAP_FAILED)return;
    char path[1024];std::snprintf(path,sizeof path,"%s/x64arm-heap-%d-%u.txt",report_directory(),static_cast<int>(::getpid()),sequence);
    if(auto* out=std::fopen(path,"w")){
        task_vm_info_data_t info{};mach_msg_type_number_t count=TASK_VM_INFO_COUNT;
        (void)::task_info(mach_task_self(),TASK_VM_INFO,reinterpret_cast<task_info_t>(&info),&count);
        malloc_statistics_t heap{};::malloc_zone_statistics(nullptr,&heap);
        std::uint64_t bytes=0,live=0;
        os_unfair_lock_lock(&lock);
        for(std::size_t n=0;n<site_slots;++n)rows[n]={sites[n].bytes,sites[n].count};
        for(std::size_t n=0;n<block_slots;++n)if(const auto& block=blocks[n];block.address && block.size>=4096)
            rows[block.site].bytes-=(std::uint64_t{block.size}<<4)-dirty_bytes(block.address,std::uint64_t{block.size}<<4);
        os_unfair_lock_unlock(&lock);
        for(std::size_t n=0;n<site_slots;++n){bytes+=rows[n].bytes;live+=rows[n].count;}
        std::fprintf(out,"pid=%d footprint=%llu internal=%llu compressed=%llu malloc_used=%zu malloc_mapped=%zu traced=%llu blocks=%llu external=%llu reusable=%llu\n",
            static_cast<int>(::getpid()),info.phys_footprint,info.internal,info.compressed,heap.size_in_use,heap.size_allocated,
            static_cast<unsigned long long>(bytes),static_cast<unsigned long long>(live),info.external,info.reusable);
        // 逐頁讀取內容會改變共用頁的計帳，執行中的快照不做，才不影響後續量測。
        regions(out,false);
        const auto slide=static_cast<std::uintptr_t>(_dyld_get_image_vmaddr_slide(0));
        for(std::size_t n=0;n<site_slots;++n)if(rows[n].count){
            std::fprintf(out,"%llu %llu",static_cast<unsigned long long>(rows[n].bytes),static_cast<unsigned long long>(rows[n].count));write_stack(out,sites[n],slide);}
        std::fclose(out);
    }
    ::munmap(rows,site_slots*sizeof(Row));
}
void* report(void*){
    char trigger[1024];std::snprintf(trigger,sizeof trigger,"%s/x64arm-heap-%d.go",report_directory(),static_cast<int>(::getpid()));
    for(unsigned second=0,sequence=0;second<delay;++second){::sleep(1);if(!::unlink(trigger))snapshot(++sequence);}
    auto* order=static_cast<std::uint32_t*>(::mmap(nullptr,site_slots*4,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,trace_tag,0));
    if(order==MAP_FAILED)return nullptr;
    char path[1024];std::snprintf(path,sizeof path,"%s/x64arm-heap-%d.txt",report_directory(),static_cast<int>(::getpid()));
    auto* out=std::fopen(path,"w");if(!out)return nullptr;
    task_vm_info_data_t info{};mach_msg_type_number_t count=TASK_VM_INFO_COUNT;
    (void)::task_info(mach_task_self(),TASK_VM_INFO,reinterpret_cast<task_info_t>(&info),&count);
    malloc_statistics_t heap{};::malloc_zone_statistics(nullptr,&heap);
    const auto slide=static_cast<std::uintptr_t>(_dyld_get_image_vmaddr_slide(0));
    std::size_t used=0;std::uint64_t bytes=0,live=0;
    // 先停用勾點再走訪；排序與輸出可能配置記憶體，不能在持鎖時進行。
    malloc_logger=nullptr;
    os_unfair_lock_lock(&lock);
    for(std::size_t n=0;n<block_slots;++n)if(const auto& block=blocks[n];block.address && block.size>=4096)
        sites[block.site].bytes-=(std::uint64_t{block.size}<<4)-dirty_bytes(block.address,std::uint64_t{block.size}<<4);
    for(std::uint32_t n=0;n<site_slots;++n)if(sites[n].count){order[used++]=n;bytes+=sites[n].bytes;live+=sites[n].count;}
    os_unfair_lock_unlock(&lock);
    std::sort(order,order+used,[](auto a,auto b){return sites[a].bytes>sites[b].bytes;});
    std::fprintf(out,"pid=%d footprint=%llu internal=%llu compressed=%llu malloc_used=%zu malloc_mapped=%zu traced=%llu blocks=%llu dropped=%llu external=%llu reusable=%llu\n",
        static_cast<int>(::getpid()),info.phys_footprint,info.internal,info.compressed,heap.size_in_use,heap.size_allocated,
        static_cast<unsigned long long>(bytes),static_cast<unsigned long long>(live),static_cast<unsigned long long>(dropped),info.external,info.reusable);
    malloc_pages(out);regions(out,true);surfaces(out);
    const auto stack=[&](const Site& site){write_stack(out,site,slide);};
    for(std::size_t n=0;n<used;++n){
        const auto& site=sites[order[n]];
        std::fprintf(out,"%llu %llu",static_cast<unsigned long long>(site.bytes),static_cast<unsigned long long>(site.count));stack(site);
    }
    std::fprintf(out,"@small live=%llu peak=%llu\n",static_cast<unsigned long long>(small_live),static_cast<unsigned long long>(small_peak));
    const auto released_since_peak=[](const Site& site){return site.peak>site.small?site.peak-site.small:0;};
    used=0;for(std::uint32_t n=0;n<site_slots;++n)if(released_since_peak(sites[n])>=65536)order[used++]=n;
    std::sort(order,order+used,[&](auto a,auto b){return released_since_peak(sites[a])>released_since_peak(sites[b]);});
    for(std::size_t n=0;n<used;++n){
        const auto& site=sites[order[n]];
        std::fprintf(out,"@peak %llu %llu",static_cast<unsigned long long>(site.peak),static_cast<unsigned long long>(site.small));stack(site);
    }
    // 2 MiB 以下合計的最高點（@total）：差額就是配置器曾經擴張、之後不會歸還的部分。
    std::fprintf(out,"@totals live=%llu peak=%llu\n",static_cast<unsigned long long>(total_live),static_cast<unsigned long long>(total_peak));
    const auto dropped_since_top=[](const Site& site){return site.total>site.pooled?site.total-site.pooled:0;};
    used=0;for(std::uint32_t n=0;n<site_slots;++n)if(dropped_since_top(sites[n])>=65536)order[used++]=n;
    std::sort(order,order+used,[&](auto a,auto b){return dropped_since_top(sites[a])>dropped_since_top(sites[b]);});
    for(std::size_t n=0;n<used;++n){
        const auto& site=sites[order[n]];
        std::fprintf(out,"@total %llu %llu",static_cast<unsigned long long>(site.total),static_cast<unsigned long long>(site.pooled));stack(site);
    }
    // 啟動期間用完的區塊仍占著髒頁：要求配置器歸還空頁，核對能收回多少。
    const auto footprint=[]{task_vm_info_data_t now{};mach_msg_type_number_t words=TASK_VM_INFO_COUNT;
        (void)::task_info(mach_task_self(),TASK_VM_INFO,reinterpret_cast<task_info_t>(&now),&words);return now.phys_footprint;};
    const auto before=footprint();const auto started=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    const auto released=::malloc_zone_pressure_relief(nullptr,0);
    std::fprintf(out,"@relief before=%llu after=%llu released=%zu microseconds=%llu\n",before,footprint(),released,
        (clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-started)/1000);
    std::fclose(out);return nullptr;
}
__attribute__((constructor)) void start(){
    const auto* value=std::getenv("X64ARM_TRACE_HEAP");if(!value || !*value)return;
    delay=static_cast<unsigned>(std::strtoul(value,nullptr,10));if(!delay)return;
    auto* first=::mmap(nullptr,site_slots*sizeof(Site),PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,trace_tag,0);
    auto* second=::mmap(nullptr,block_slots*sizeof(Block),PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,trace_tag,0);
    if(first==MAP_FAILED || second==MAP_FAILED)return;
    sites=static_cast<Site*>(first);blocks=static_cast<Block*>(second);
    malloc_logger=record;
    pthread_t thread;if(!::pthread_create(&thread,nullptr,report,nullptr))::pthread_detach(thread);
}
}
