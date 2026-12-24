// 中大型配置（C++ new 的 16 KiB 以上）的分頁配置區。
// 引擎以 4 KiB 頁執行，而這種程序的 madvise（MADV_FREE_REUSABLE、MADV_FREE、MADV_DONTNEED）回報成功卻不歸還實體頁，
// 系統配置器因此留住每個程序曾經用過的最高量：建碼、讀檔與登錄交易的暫時緩衝用完後，頁面仍占著實體記憶體。
// 真正歸還的唯一方法是解除「整個」記憶體物件的映射。只重新映射物件的一部分時，程序的占用數字會下降，但實體頁要等
// 整個物件消失才釋放（以全機匿名頁統計實測）。因此：
// ・一次保留一段位址，每個配置在其中自成一個映射，與下一個之間留一頁不可存取，核心不會把相鄰映射併成同一個物件。
// ・釋放的映射先保留供同級大小重用，連續約 1～2 個週期（每週期 0.5 秒）沒有再用到才整個解除。
//   長度每倍增分四級，同一級可直接重用；保留中的映射不切割也不合併。
// ・登錄為 malloc 區：libc++ 等系統函式庫以 free() 釋放這裡的指標時，由系統找到本區處理。
// 小於 16 KiB 的配置與 malloc()／calloc() 不經過這裡。X64ARM_PAGE_HEAP=0 停用（對照用）。
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <malloc/malloc.h>
#include <new>
#include <os/lock.h>
#include <string_view>
#include <sys/mman.h>
#include <unistd.h>

extern "C" void (*malloc_logger)(std::uint32_t type,std::uintptr_t zone,std::uintptr_t second,std::uintptr_t third,std::uintptr_t result,std::uint32_t skip);

namespace {
constexpr std::size_t threshold=std::size_t{16}<<10,reserve=std::size_t{16}<<30;
constexpr int tag=VM_MAKE_TAG(VM_MEMORY_APPLICATION_SPECIFIC_14);
// 閒置映射的合計上限：超過時下一次計時就從最舊的開始歸還，不等它們滿週期。
constexpr std::size_t dirty_limit=std::size_t{128}<<20;
// 每個映射在核心各有一筆項目；超過此數就交回系統配置器，不讓大量長壽區塊拖慢頁錯誤。
constexpr std::size_t block_limit=std::size_t{1}<<16;
constexpr std::int64_t period=NSEC_PER_SEC/2;
enum class State:std::uint8_t {None,Used,Dirty,Clean,Releasing};
// 每一段連續頁（含尾端的間隔頁）只有首、尾兩頁的資料有效；其餘頁的表格不觸碰。序號 0 保留為「無」。
struct Page {std::uint32_t length{},next{},previous{},newer{},older{},stamp{};State state{};};
constexpr std::size_t bins=136;
struct FreeList {std::array<std::uint32_t,bins> head{};std::array<std::uint64_t,3> occupied{};};

// 位址範圍外的初值：任何使用者位址減去它都遠大於保留長度，未啟用時一律判定不屬於本區。
constinit std::atomic<std::uintptr_t> base{std::uintptr_t{1}<<48};
constinit Page* pages=nullptr;
constinit unsigned shift=0;
constinit std::uint32_t limit=0,top=1,epoch=2,oldest=0,newest=0;
constinit std::size_t live_pages=0,peak_pages=0,dirty_pages=0,live_blocks=0,dirty_blocks=0;
constinit bool ticking=false;
constinit FreeList dirty_runs,clean_runs;
constinit os_unfair_lock lock=OS_UNFAIR_LOCK_INIT;
struct Guard {
    Guard() noexcept {os_unfair_lock_lock(&lock);}
    ~Guard(){os_unfair_lock_unlock(&lock);}
    Guard(const Guard&)=delete;Guard& operator=(const Guard&)=delete;
};

// 63 頁以下每頁一級，之後每次倍增分四級。
constexpr std::size_t floor_bin(std::uint32_t length) noexcept {
    if(length<64)return length;
    const auto high=static_cast<unsigned>(std::bit_width(length))-1;
    return 64+(high-6)*4+((length>>(high-2))&3);
}
// 此級以上的每一段都至少有 length 頁。
constexpr std::size_t ceiling_bin(std::uint32_t length) noexcept {
    const auto bin=floor_bin(length);if(length<64)return bin;
    const auto high=static_cast<unsigned>(std::bit_width(length))-1;
    return length&((std::uint32_t{1}<<(high-2))-1)?bin+1:bin;
}
static_assert(floor_bin(63)==63 && floor_bin(64)==64 && floor_bin(79)==64 && floor_bin(80)==65 && ceiling_bin(64)==64 && ceiling_bin(65)==65 && ceiling_bin(80)==65);
// 配置長度（不含間隔頁）進位到級距：8 頁以下每頁一級，之後每倍增四級。未寫到的頁不占實體記憶體。
constexpr std::uint32_t rounded(std::uint32_t length) noexcept {
    if(length<=8)return length;
    const auto step=std::uint32_t{1}<<(static_cast<unsigned>(std::bit_width(length-1))-3);return (length+step-1)&~(step-1);
}
static_assert(rounded(4)==4 && rounded(9)==10 && rounded(10)==10 && rounded(16)==16 && rounded(17)==20 && rounded(33)==40 && rounded(256)==256 && rounded(257)==320);
static_assert(floor_bin(static_cast<std::uint32_t>((reserve>>12)-1))<bins-1);

FreeList& list_of(State state) noexcept {return state==State::Dirty?dirty_runs:clean_runs;}
void mark(std::uint32_t first,std::uint32_t length,State state) noexcept {
    pages[first].length=length;pages[first].state=state;
    auto& last=pages[first+length-1];last.length=length;last.state=state;
}
// 放進對應的串列。可重用的映射另依釋放時間排列。
void insert(std::uint32_t first,std::uint32_t length,State state) noexcept {
    mark(first,length,state);auto& run=pages[first];auto& list=list_of(state);const auto bin=floor_bin(length);
    run.previous=0;run.next=list.head[bin];if(run.next)pages[run.next].previous=first;
    list.head[bin]=first;list.occupied[bin/64]|=std::uint64_t{1}<<(bin%64);
    if(state!=State::Dirty)return;
    run.stamp=epoch;dirty_pages+=length;++dirty_blocks;
    run.newer=0;run.older=newest;if(newest)pages[newest].newer=first;else oldest=first;newest=first;
}
void remove(std::uint32_t first) noexcept {
    auto& run=pages[first];auto& list=list_of(run.state);const auto bin=floor_bin(run.length);
    if(run.previous)pages[run.previous].next=run.next;else list.head[bin]=run.next;
    if(run.next)pages[run.next].previous=run.previous;
    if(!list.head[bin])list.occupied[bin/64]&=~(std::uint64_t{1}<<(bin%64));
    if(run.state!=State::Dirty)return;
    dirty_pages-=run.length;--dirty_blocks;
    if(run.older)pages[run.older].newer=run.newer;else oldest=run.newer;
    if(run.newer)pages[run.newer].older=run.older;else newest=run.older;
}
// 已解除的位址：找足夠長的一段。
std::uint32_t find_clean(std::uint32_t length) noexcept {
    const auto exact=floor_bin(length),sure=ceiling_bin(length);
    if(exact!=sure){auto run=clean_runs.head[exact];for(unsigned probe=0;run && probe<8;++probe,run=pages[run].next)if(pages[run].length>=length)return run;}
    for(auto word=sure/64;word<clean_runs.occupied.size();++word){
        auto bits=clean_runs.occupied[word];if(word==sure/64)bits&=~std::uint64_t{0}<<(sure%64);
        if(bits)return clean_runs.head[word*64+static_cast<std::size_t>(std::countr_zero(bits))];
    }
    return 0;
}
// 可重用的映射：整個沿用，因此只接受多出不到四分之一的。
std::uint32_t find_dirty(std::uint32_t length) noexcept {
    const auto most=length+length/4;
    for(auto bin=floor_bin(length);bin<=floor_bin(most);++bin){
        auto run=dirty_runs.head[bin];
        for(unsigned probe=0;run && probe<8;++probe,run=pages[run].next)if(pages[run].length>=length && pages[run].length<=most)return run;
    }
    return 0;
}
// 解除後的位址與前後相鄰的合併。
void give_back(std::uint32_t first,std::uint32_t length) noexcept {
    if(first>1 && pages[first-1].state==State::Clean){const auto size=pages[first-1].length;first-=size;length+=size;remove(first);}
    if(const auto next=first+length;next<top && pages[next].state==State::Clean){length+=pages[next].length;remove(next);}
    insert(first,length,State::Clean);
}
bool map(std::uint32_t run,std::uint32_t length,int protection) noexcept {
    return ::mmap(reinterpret_cast<void*>(base.load(std::memory_order_relaxed)+(std::uintptr_t{run}<<shift)),std::size_t{length}<<shift,protection,
        MAP_PRIVATE|MAP_ANON|MAP_NORESERVE|MAP_FIXED,tag,0)!=MAP_FAILED;
}
void tick(void*);
void schedule(std::int64_t delay) noexcept {
    dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW,delay),dispatch_get_global_queue(QOS_CLASS_UTILITY,0),nullptr,tick);
}
void tick(void*){
    os_unfair_lock_lock(&lock);++epoch;
    while(oldest && (epoch-pages[oldest].stamp>=2 || (dirty_pages<<shift)>dirty_limit)){
        const auto run=oldest,length=pages[run].length;
        // 解除映射可能要數毫秒（數百 MiB 的讀檔緩衝）；期間不持鎖，其他執行緒看到此狀態不會取用或合併。
        remove(run);mark(run,length,State::Releasing);os_unfair_lock_unlock(&lock);
        const bool unmapped=map(run,length-1,PROT_NONE);
        os_unfair_lock_lock(&lock);
        if(unmapped)give_back(run,length);else{insert(run,length,State::Dirty);break;}
    }
    const bool again=ticking=oldest!=0;os_unfair_lock_unlock(&lock);
    if(again)schedule(period);
}
bool contains(const void* pointer) noexcept {return reinterpret_cast<std::uintptr_t>(pointer)-base.load(std::memory_order_relaxed)<reserve;}
void* allocate(std::size_t bytes) noexcept {
    if(!pages || bytes>reserve/2)return nullptr;
    const auto length=rounded(static_cast<std::uint32_t>((bytes+(std::size_t{1}<<shift)-1)>>shift))+1; // 多一頁間隔
    std::uint32_t run=0;bool fresh=false;
    {
        const Guard scope;
        if((run=find_dirty(length)))remove(run);
        else{
            if(live_blocks+dirty_blocks>=block_limit)return nullptr;
            run=find_clean(length);
            if(!run && pages[top-1].state==State::Clean)run=top-pages[top-1].length; // 尾端的空位不夠長時就地延伸
            const auto size=run?pages[run].length:0;
            if(size<length && length-size>limit-top)return nullptr;
            if(!run){run=top;top+=length;}
            else{remove(run);if(size<length)top=run+length;else if(size>length)insert(run+length,size-length,State::Clean);}
            pages[run].length=length;fresh=true;
        }
        const auto size=pages[run].length;mark(run,size,State::Used);++live_blocks;live_pages+=size;peak_pages=std::max(peak_pages,live_pages);
    }
    if(fresh && !map(run,length-1,PROT_READ|PROT_WRITE)){
        const Guard scope;--live_blocks;live_pages-=length;give_back(run,length);return nullptr;
    }
    auto* result=reinterpret_cast<void*>(base.load(std::memory_order_relaxed)+(std::uintptr_t{run}<<shift));
    if(auto* log=malloc_logger)log(2U|8U,0,bytes,0,reinterpret_cast<std::uintptr_t>(result),0);
    return result;
}
std::uint32_t used_run(const void* pointer) noexcept {
    const auto offset=reinterpret_cast<std::uintptr_t>(pointer)-base.load(std::memory_order_relaxed);
    if(offset>=reserve || offset&((std::uintptr_t{1}<<shift)-1))return 0;
    const auto run=static_cast<std::uint32_t>(offset>>shift);
    return run && run<top && pages[run].state==State::Used?run:0;
}
void release(void* pointer) noexcept {
    if(auto* log=malloc_logger)log(4U|8U,0,reinterpret_cast<std::uintptr_t>(pointer),0,0,0);
    bool start=false,over=false;
    {
        const Guard scope;const auto run=used_run(pointer);
        if(!run){static constexpr char text[]="x64arm: 釋放了不屬於分頁配置區的指標\n";(void)!::write(2,text,sizeof text-1);std::abort();}
        const auto length=pages[run].length;--live_blocks;live_pages-=length;
        insert(run,length,State::Dirty);
        over=(dirty_pages<<shift)>dirty_limit;
        if(!ticking)ticking=start=true;
    }
    if(start)schedule(over?0:period);
}

// malloc 區的介面：供 free()／malloc_size()／realloc() 與內省工具使用。
std::size_t zone_size(malloc_zone_t*,const void* pointer){const auto run=used_run(pointer);return run?std::size_t{pages[run].length-1}<<shift:0;}
void* zone_malloc(malloc_zone_t*,std::size_t size){return allocate(size?size:1);}
void* zone_calloc(malloc_zone_t*,std::size_t count,std::size_t size){
    std::size_t bytes=0;if(__builtin_mul_overflow(count,size,&bytes))return nullptr;
    auto* result=allocate(bytes?bytes:1);if(result)std::memset(result,0,bytes);return result;
}
void zone_free(malloc_zone_t*,void* pointer){if(pointer)release(pointer);}
void zone_free_sized(malloc_zone_t*,void* pointer,std::size_t){if(pointer)release(pointer);}
void* zone_realloc(malloc_zone_t* zone,void* pointer,std::size_t size){
    if(!pointer)return zone_malloc(zone,size);
    const auto current=zone_size(zone,pointer);
    if(size<=current && size>current/2)return pointer;
    auto* result=size>=threshold?allocate(size):nullptr;if(!result)result=std::malloc(size?size:1);
    if(!result)return nullptr;
    std::memcpy(result,pointer,std::min(size,current));release(pointer);return result;
}
void* zone_memalign(malloc_zone_t*,std::size_t alignment,std::size_t size){return alignment<=(std::size_t{1}<<shift)?allocate(size?size:1):nullptr;}
void zone_destroy(malloc_zone_t*){}
kern_return_t zone_enumerate(task_t task,void* context,unsigned type,vm_address_t,memory_reader_t,vm_range_recorder_t record){
    if(task!=mach_task_self() || !(type&MALLOC_PTR_IN_USE_RANGE_TYPE))return KERN_SUCCESS;
    for(std::uint32_t run=1;run<top;run+=pages[run].length)if(pages[run].state==State::Used){
        vm_range_t range{base.load(std::memory_order_relaxed)+(std::uintptr_t{run}<<shift),std::size_t{pages[run].length-1}<<shift};
        record(task,context,MALLOC_PTR_IN_USE_RANGE_TYPE,&range,1);
    }
    return KERN_SUCCESS;
}
std::size_t zone_good_size(malloc_zone_t*,std::size_t size){const auto page=std::size_t{1}<<shift;return (size+page-1)&~(page-1);}
boolean_t zone_check(malloc_zone_t*){return true;}
void zone_print(malloc_zone_t*,boolean_t){}
void zone_log(malloc_zone_t*,void*){}
void zone_lock(malloc_zone_t*){os_unfair_lock_lock(&lock);}
void zone_unlock(malloc_zone_t*){os_unfair_lock_unlock(&lock);}
void zone_reset_lock(malloc_zone_t*){lock=OS_UNFAIR_LOCK_INIT;}
boolean_t zone_locked(malloc_zone_t*){if(!os_unfair_lock_trylock(&lock))return true;os_unfair_lock_unlock(&lock);return false;}
void zone_statistics(malloc_zone_t*,malloc_statistics_t* result){
    result->blocks_in_use=static_cast<unsigned>(live_blocks);result->size_in_use=live_pages<<shift;
    result->max_size_in_use=peak_pages<<shift;result->size_allocated=(live_pages+dirty_pages)<<shift;
}
constinit malloc_introspection_t introspection{};
constinit malloc_zone_t zone{};

__attribute__((constructor)) void start(){
    if(const auto* value=std::getenv("X64ARM_PAGE_HEAP");value && std::string_view(value)=="0")return;
    const auto page=static_cast<std::size_t>(::getpagesize());shift=static_cast<unsigned>(std::countr_zero(page));
    const auto count=reserve>>shift;
    auto* memory=::mmap(nullptr,reserve,PROT_NONE,MAP_PRIVATE|MAP_ANON|MAP_NORESERVE,tag,0);
    if(memory==MAP_FAILED)return;
    auto* table=::mmap(nullptr,count*sizeof(Page),PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON|MAP_NORESERVE,tag,0);
    if(table==MAP_FAILED){::munmap(memory,reserve);return;}
    introspection.enumerator=zone_enumerate;introspection.good_size=zone_good_size;introspection.check=zone_check;introspection.print=zone_print;
    introspection.log=zone_log;introspection.force_lock=zone_lock;introspection.force_unlock=zone_unlock;introspection.statistics=zone_statistics;
    introspection.zone_locked=zone_locked;introspection.reinit_lock=zone_reset_lock;
    zone.size=zone_size;zone.malloc=zone_malloc;zone.calloc=zone_calloc;zone.valloc=zone_malloc;zone.free=zone_free;zone.realloc=zone_realloc;
    zone.destroy=zone_destroy;zone.zone_name="x64arm-page-heap";zone.introspect=&introspection;zone.version=9;
    zone.memalign=zone_memalign;zone.free_definite_size=zone_free_sized;
    limit=static_cast<std::uint32_t>(count);base.store(reinterpret_cast<std::uintptr_t>(memory),std::memory_order_relaxed);
    // 先登錄再開放配置：之後交出的每個指標，系統的 free() 都找得到。
    ::malloc_zone_register(&zone);pages=static_cast<Page*>(table);
}

void* obtain(std::size_t size) noexcept {
    if(size>=threshold)if(auto* result=allocate(size))return result;
    return std::malloc(size?size:1);
}
void* obtain(std::size_t size,std::size_t alignment) noexcept {
    if(size>=threshold && alignment<=threshold/4)if(auto* result=allocate(size))return result;
    void* result=nullptr;return ::posix_memalign(&result,std::max(alignment,sizeof(void*)),size?size:1)?nullptr:result;
}
template<class... Arguments> void* obtain_or_throw(Arguments... arguments){
    for(;;){
        if(auto* result=obtain(arguments...))return result;
        const auto handler=std::get_new_handler();if(!handler)throw std::bad_alloc();
        handler();
    }
}
template<class... Arguments> void* obtain_or_null(Arguments... arguments) noexcept {
    try{return obtain_or_throw(arguments...);}catch(...){return nullptr;}
}
inline void discard(void* pointer) noexcept {if(contains(pointer))release(pointer);else std::free(pointer);}
}
// 連結時不匯出（見 CMakeLists.txt）：系統函式庫繼續使用自己的版本，不因此改寫共用快取的頁面。
void* operator new(std::size_t size){return obtain_or_throw(size);}
void* operator new[](std::size_t size){return obtain_or_throw(size);}
void* operator new(std::size_t size,const std::nothrow_t&) noexcept {return obtain_or_null(size);}
void* operator new[](std::size_t size,const std::nothrow_t&) noexcept {return obtain_or_null(size);}
void* operator new(std::size_t size,std::align_val_t alignment){return obtain_or_throw(size,static_cast<std::size_t>(alignment));}
void* operator new[](std::size_t size,std::align_val_t alignment){return obtain_or_throw(size,static_cast<std::size_t>(alignment));}
void* operator new(std::size_t size,std::align_val_t alignment,const std::nothrow_t&) noexcept {return obtain_or_null(size,static_cast<std::size_t>(alignment));}
void* operator new[](std::size_t size,std::align_val_t alignment,const std::nothrow_t&) noexcept {return obtain_or_null(size,static_cast<std::size_t>(alignment));}
void operator delete(void* pointer) noexcept {discard(pointer);}
void operator delete[](void* pointer) noexcept {discard(pointer);}
void operator delete(void* pointer,std::size_t) noexcept {discard(pointer);}
void operator delete[](void* pointer,std::size_t) noexcept {discard(pointer);}
void operator delete(void* pointer,const std::nothrow_t&) noexcept {discard(pointer);}
void operator delete[](void* pointer,const std::nothrow_t&) noexcept {discard(pointer);}
void operator delete(void* pointer,std::align_val_t) noexcept {discard(pointer);}
void operator delete[](void* pointer,std::align_val_t) noexcept {discard(pointer);}
void operator delete(void* pointer,std::size_t,std::align_val_t) noexcept {discard(pointer);}
void operator delete[](void* pointer,std::size_t,std::align_val_t) noexcept {discard(pointer);}
void operator delete(void* pointer,std::align_val_t,const std::nothrow_t&) noexcept {discard(pointer);}
void operator delete[](void* pointer,std::align_val_t,const std::nothrow_t&) noexcept {discard(pointer);}
