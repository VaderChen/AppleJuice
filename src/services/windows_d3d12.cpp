#include "d3d_format_support.hpp"
#include "dxgi_frame_statistics.hpp"
#include "x64arm/gpu_memory.hpp"
#include "x64arm/host_yield.hpp"
#include "x64arm/resource_usage.hpp"
#include "d3d12_shader_pending.hpp"
#include "pipeline_shader_prepare.hpp"
#include "parallel_mapping_lock.hpp"
#include "graphics_view_flags.hpp"
#include "autorelease_scope.hpp"
#include "d3d11on12_bridge.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/windows_opengl.hpp"
#include "x64arm/d3d12_abi.hpp"
#include "x64arm/gpu_timeline.hpp"
#include "x64arm/unicode.hpp"
#include "windows_display_identity.hpp"
#include "builtin_module_data.hpp"
#include "monotonic_clock.hpp"
#include "x64arm/shared_wake.hpp"
#include "d3d12_root_binding_layout.h"
#include "d3d12_descriptor_layout.h"
#include "d3d12_object_layout.h"
#include "guest_reference_count.hpp"
#include "d3d_stream_output.hpp"
#include <filesystem>
#include <fstream>
#include <vkd3d_shader.h>
#include <algorithm>
#include <atomic>
#include <unordered_map>
#include <unordered_set>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <exception>
#include <list>
#include <map>
#include <numeric>
#include <optional>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>
#include <sys/mman.h>
#include <pthread.h>
#include <unistd.h>

namespace x64arm {
namespace detail {std::shared_ptr<void> host_anonymous_pages(std::size_t size);} // windows_mapping.cpp
// Direct3D 12：與 D3D9／10／11 共用同一 Metal 圖形後端（NativeGraphics）。
// 命令清單於錄製時保存參數，ExecuteCommandLists 依序重播為 NativeGraphics 呼叫後同步完成，佇列 Signal 隨後生效。
// UPLOAD／READBACK 堆積的資源以客體記憶體為後備，Map 直接回傳該位址；DEFAULT 堆積資源位於 GPU。
// 根簽章以 vkd3d-shader 序列化／解析；SM5.0 著色器沿用 HLSLcc，SM5.1／DXIL 經 SPIR-V 轉 MSL。
// 運算、繪圖、交換鏈、間接命令、Bundle、條件執行與 UAV 清除均使用共用 NativeGraphics／Metal 後端。
// 參考：https://learn.microsoft.com/windows/win32/direct3d12/directx-12-programming-guide
// D3D12 重播的 Metal 編碼執行緒（預設開啟，X64ARM_D3D12_COMMAND_THREAD=0 關閉）：裝置後端包上 MetalCommandThread，提交執行緒只做 D3D12
// 前端翻譯，繪製、運算、複製與描述元鏡像更新依序交給編碼執行緒，兩段並行（原本同一條執行緒約各占一半）。
// 繪製狀態以環狀池傳遞：重播的 draw 狀態整份約 64 KB，每次繪製整份複製太貴；池格只複製著色器綁定實際讀取的槽位
// 並記下設定過的槽位，下次重用前清除。池格以排入序號確認編碼執行緒已用完才重用。
struct D3D12DrawPool {
    struct Slot {GraphicsDraw draw;std::uint64_t ticket{};std::array<std::vector<std::pair<std::uint8_t,std::uint8_t>>,6> set;};
    std::vector<std::unique_ptr<Slot>> slots;std::size_t next{};
    // 池格數＝前端可領先編碼執行緒的繪製數；X64ARM_D3D12_DRAW_POOL=<格數>（16～1024）調整，對照用。
    static unsigned capacity(){static const unsigned value=[] {const auto* text=std::getenv("X64ARM_D3D12_DRAW_POOL");
        return text?std::clamp<unsigned>(static_cast<unsigned>(std::strtoul(text,nullptr,10)),16,1024):64U;}();return value;}
    D3D12DrawPool(){slots.reserve(capacity());for(unsigned i=0;i<capacity();++i)slots.push_back(std::make_unique<Slot>());}
    // wait_ns：等池格空出（編碼執行緒尚未用完）的累計時間，供提交統計分開列出等待與複製。
    std::uint64_t wait_ns{};
    // 指派前先比較：池格上一次（數十次繪製前）的內容常與這次相同（同一批目標、取樣器、頂點緩衝、描述元堆積），
    // 相同就不重新指派，省去 shared_ptr 參照計數的原子操作（編碼執行緒同時讀寫同一批資源的計數，會互搶快取列）。
    // X64ARM_D3D12_POOL_SHARE=0 恢復每次重設再複製（對照用）。
    template<class T> static void share(std::shared_ptr<T>& to,const std::shared_ptr<T>& from){if(to!=from)to=from;}
    static void share(GraphicsView& to,const GraphicsView& from){
        share(to.resource,from.resource);share(to.counter,from.counter);
        to.format=from.format;to.level=from.level;to.levels=from.levels;to.slice=from.slice;to.slices=from.slices;
        to.first=from.first;to.count=from.count;to.flags=from.flags;to.dimension=from.dimension;to.stride=from.stride;to.counter_offset=from.counter_offset;to.swizzle=from.swizzle;
    }
    static bool share_enabled(){static const bool value=[] {const auto* text=std::getenv("X64ARM_D3D12_POOL_SHARE");return !text || std::string_view(text)!="0";}();return value;}
    Slot& fill(NativeGraphics& native,const GraphicsDraw& source){
        auto& slot=*slots[next];next=(next+1)%slots.size();
        if(slot.ticket){
            static const bool timing=std::getenv("X64ARM_TRACE_D3D12_SUBMIT")!=nullptr;
            const auto start=timing?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};native.graphics_sync_until(slot.ticket);
            if(timing)wait_ns+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count());
        }
        auto& target=slot.draw;const bool keep=share_enabled();
        for(unsigned s=0;s<target.stages.size();++s){
            auto& stage=target.stages.edit(s);const auto& from=source.stages[s];
            // 這次設定的槽位（種類 0 常數、1 資源、2 取樣器、3 UAV）；上次設定、這次沒設定的才清除。
            std::array<std::uint64_t,2> resources{};std::uint32_t constants=0,samplers=0,unordered=0;
            const auto mark=[&](std::uint8_t kind,std::uint8_t index){
                switch(kind){case 0:constants|=1U<<index;break;case 1:resources[index>>6]|=std::uint64_t{1}<<(index&63U);break;case 2:samplers|=1U<<index;break;default:unordered|=1U<<index;break;}};
            const auto marked=[&](std::uint8_t kind,std::uint8_t index){
                switch(kind){case 0:return ((constants>>index)&1U)!=0;case 1:return ((resources[index>>6]>>(index&63U))&1U)!=0;case 2:return ((samplers>>index)&1U)!=0;default:return ((unordered>>index)&1U)!=0;}};
            // 與暫存清單交換（不配置）：previous 取得上次的設定清單，池格清單沿用暫存的容量重新填寫。
            thread_local std::vector<std::pair<std::uint8_t,std::uint8_t>> previous;previous.clear();previous.swap(slot.set[s]);
            if(!keep){
                for(const auto [kind,index]:previous)switch(kind){
                    case 0:stage.constants[index].reset();stage.constant_offsets[index]=0;break;
                    case 1:stage.resources.clear(index);break;
                    case 2:stage.samplers[index].reset();break;
                    default:stage.unordered[index]={};break;
                }
                previous.clear();stage.tables.clear();stage.shader.reset();
            }
            bool tables=false;
            if(from.shader){
                share(stage.shader,from.shader);
                for(const auto& binding:from.shader->bindings){
                    const auto index=binding.slot;
                    switch(binding.type){
                        case 0:if(index<stage.constants.size()){share(stage.constants[index],from.constants[index]);stage.constant_offsets[index]=from.constant_offsets[index];slot.set[s].emplace_back(0,index);mark(0,static_cast<std::uint8_t>(index));}break;
                        case 1:case 3:if(index<stage.resources.size()){share(stage.resources.edit(index),from.resources[index]);slot.set[s].emplace_back(1,index);mark(1,static_cast<std::uint8_t>(index));}break;
                        case 2:if(index<stage.samplers.size()){share(stage.samplers[index],from.samplers[index]);slot.set[s].emplace_back(2,index);mark(2,static_cast<std::uint8_t>(index));}break;
                        case 4:case 5:if(index<stage.unordered.size()){share(stage.unordered[index],from.unordered[index]);slot.set[s].emplace_back(3,index);mark(3,static_cast<std::uint8_t>(index));}break;
                        default:
                            if(!tables){
                                tables=true;stage.tables.resize(from.tables.size());
                                for(std::size_t t=0;t<from.tables.size();++t){
                                    auto& to=stage.tables[t];const auto& table=from.tables[t];
                                    to.type=table.type;to.space=table.space;to.slot=table.slot;to.offset=table.offset;share(to.heap,table.heap);
                                    to.views.resize(table.views.size());for(std::size_t v=0;v<table.views.size();++v)share(to.views[v],table.views[v]);
                                }
                            }
                            break;
                    }
                }
            }else stage.shader.reset();
            if(!tables)stage.tables.clear();
            for(const auto [kind,index]:previous)if(!marked(kind,index))switch(kind){
                case 0:stage.constants[index].reset();stage.constant_offsets[index]=0;break;
                case 1:stage.resources.clear(index);break;
                case 2:stage.samplers[index].reset();break;
                default:stage.unordered[index]={};break;
            }
        }
        for(std::size_t i=0;i<target.stream_targets.size();++i)share(target.stream_targets[i],source.stream_targets[i]);
        share(target.stream_statistics,source.stream_statistics);
        // 輸入佈局與混色／深度／光柵狀態由 PSO 決定：序號相同（非零）就沿用池格內容。
        if(!keep || !source.pipeline_serial || target.pipeline_serial!=source.pipeline_serial){
            target.layout=source.layout;target.blend=source.blend;target.depth_state=source.depth_state;target.raster=source.raster;target.sample_mask=source.sample_mask;
        }
        for(std::size_t i=0;i<target.vertices.size();++i){share(target.vertices[i].resource,source.vertices[i].resource);target.vertices[i].stride=source.vertices[i].stride;target.vertices[i].offset=source.vertices[i].offset;}
        share(target.indices,source.indices);target.index_format=source.index_format;target.index_offset=source.index_offset;
        target.topology=source.topology;for(std::size_t i=0;i<target.targets.size();++i)share(target.targets[i],source.targets[i]);share(target.depth,source.depth);
        target.viewports=source.viewports;target.scissors=source.scissors;
        target.blend_factor=source.blend_factor;
        target.stencil_reference=source.stencil_reference;target.count=source.count;target.start=source.start;
        target.instances=source.instances;target.start_instance=source.start_instance;target.base_vertex=source.base_vertex;
        target.alpha_function=source.alpha_function;target.alpha_reference=source.alpha_reference;target.indexed=source.indexed;
        share(target.visibility,source.visibility);target.visibility_offset=source.visibility_offset;share(target.indirect,source.indirect);target.indirect_offset=source.indirect_offset;
        target.indirect_count=source.indirect_count;target.indirect_stride=source.indirect_stride;
        target.pipeline_serial=source.pipeline_serial;target.explicit_uav_order=source.explicit_uav_order;
        target.mesh=source.mesh;target.mesh_groups=source.mesh_groups;
        return slot;
    }
};
struct D3D12BindPlan;
struct D3D12State {
    template<class T> static std::unordered_map<std::uint64_t,T> reserved(std::size_t count){std::unordered_map<std::uint64_t,T> table;table.reserve(count);return table;}
    enum class Kind {Device,Queue,Allocator,List,Fence,Resource,DescriptorHeap,RootSignature,Pipeline,QueryHeap,Heap,Blob,CommandSignature,SwapChain,PipelineLibrary};
    // 參照計數在客體物件的 X64ARM_D3D12_OBJECT_REFERENCES 欄位（見 d3d12_adjust_references），客體常式可直接增減。
    struct PrivateData {
        std::vector<std::uint8_t> bytes;
        std::uint64_t interface_pointer{};
    };
    struct Object {
        Kind kind{};
        std::uint64_t device{};
        std::map<std::array<std::uint8_t,16>,PrivateData> data;
        bool has_interfaces()const{
            return std::ranges::any_of(data,[](const auto& entry){return entry.second.interface_pointer!=0;});
        }
    };
    // 描述區塊只在持有圖形鎖時操作。未滿的區塊在前，整批用完移至尾端，既有位置不受影響。
    struct DescriptionBlock {
        std::uint64_t base{};
        std::uint32_t free{},all_slots{};
    };
    std::list<DescriptionBlock> descriptions;
    std::uint64_t spare_description_base{};
    struct TileStorage {
        // 保留（分塊）資源：後端磚形狀與 mip 尾段，以及客體可見的對映狀態（整體磚序號 → heap 物件與 heap 內磚序號），
        // CopyTileMappings 依此複製對映；GPU 端的對映由佇列依序套用。
        GraphicsTiling tiling;std::unordered_map<std::uint32_t,std::pair<std::uint64_t,std::uint64_t>> tiles;
        // 對映到 UPLOAD 堆積的保留緩衝磚（磚序號 → 客體位址）：由提交執行緒依佇列順序更新，重播時於 GPU 使用前上傳。
        // viewed：建立過 SRV／UAV（描述元表的鏡像只在描述元改寫時重新解析，這類資源每次提交整批上傳 CPU 磚）。
        std::map<std::uint32_t,std::uint64_t> cpu_tiles;std::uint8_t viewed{};
        // 磚別名（X64ARM_D3D12_TILE_ALIAS=0 關閉）：UPLOAD 堆積磚從第 0 塊起連續對映到同一個有宿主分頁的堆積、且沒有磚對映到其他堆積時，
        // 改以「前段共用堆積宿主分頁、其餘為零分頁」的免複製緩衝承載這個保留緩衝的全部檢視（refresh_tile_alias）：GPU 直接讀客體寫進
        // 堆積的資料，不再每次提交把磚複製到保留緩衝。Forza Horizon 6 的兩個保留緩衝（1／2 GiB，前 32／64 MiB 對映到 UPLOAD 堆積）
        // 原本每次提交各做一次整段 GPU 複製，每幀約 4 次提交、共約 384 MiB。
        // other_tiles：對映到非 UPLOAD 堆積的磚數（前端在對映當下累計，隨 TileUpdate 依佇列順序交給提交端的 tile_alias_other）。
        // tile_alias_stale：對映變動後尚未重新判定；tile_alias_pending：符合條件但在重建間隔內，到 tile_alias_after 之後再建。
        std::shared_ptr<GraphicsResource> tile_alias;std::uint64_t tile_alias_base{},tile_alias_bytes{};std::chrono::steady_clock::time_point tile_alias_after{};
        std::uint32_t other_tiles{},tile_alias_other{},tile_alias_burst{};bool tile_alias_stale{},tile_alias_pending{},tile_alias_off{};
        // 所有磚都來自 UPLOAD 堆積時，平常由磚別名直接讀堆積的宿主分頁，後端緩衝的磚對映與堆積的 GPU 影子記憶體只有複製路徑用得到。
        // 影子與堆積等大，一對映就整塊占用，所以先不建立：tile_native 為真才表示已交給後端
        //（map_native_tiles，在第一次需要複製路徑、或對映到其他堆積時補上目前全部對映），之後的更新照常逐次套用。
        bool tile_native{};
        // 以堆積宿主分頁承載的保留緩衝（後端 graphics_tile_pages_supported、不含 UAV）：Resource::gpu 直接指向程式對映到的堆積分頁，
        // 未對映的磚指向全程序共用的零分頁。有大量保留緩衝的程式通常只對映其中一小部分，整塊配置會占用數倍的記憶體。
        // host_capable 在建立時決定；host_pages 由佇列端維護：無法以分頁承載的操作（見 tile_write_prepare）改回整塊配置後為假。
        // host_tiles：依佇列順序套用後的對映（磚序號 → 宿主分頁與其擁有者）。
        // tag：這個緩衝在描述元鏡像標籤（Heap::mirror_tags）中的編號；mirrored 表示有鏡像項目已解析成目前緩衝的位址，換緩衝時要重新解析。
        struct HostTile {std::uint8_t* at{};std::shared_ptr<void> owner;};
        bool host_capable{},host_pages{},mirrored{};std::uint32_t tag{},replaced{};std::map<std::uint32_t,HostTile> host_tiles;
    };
    // 資源仍存在的旗標，由已發布的描述元翻譯共用（見 MirrorCache::published）；資源釋放時設為假。第一次發布時才配置。
    struct ResourceLife {
        std::shared_ptr<std::atomic<bool>> alive;
        ResourceLife()=default;ResourceLife(ResourceLife&&) noexcept=default;
        ResourceLife& operator=(ResourceLife&& other) noexcept {if(this!=&other){end();alive=std::move(other.alive);}return *this;}
        ~ResourceLife(){end();}
        void end() noexcept {if(alive)alive->store(false,std::memory_order_release);}
        const std::shared_ptr<std::atomic<bool>>& share(){if(!alive)alive=std::make_shared<std::atomic<bool>>(true);return alive;}
    };
    struct Resource {
        std::uint32_t dimension{},format{},height{1},depth{1},levels{1},samples{1},flags{},heap_type{1};std::uint64_t width{};
        std::uint64_t address{},cpu{},cpu_size{};std::shared_ptr<GraphicsResource> gpu;
        std::array<std::uint8_t,X64ARM_D3D12_RESOURCE_DESC_SIZE> desc{};
        std::list<DescriptionBlock>::iterator description_block{};
        std::uint32_t description_bit{},structure{};
        bool owned_cpu{true}; // placed 資源的 CPU 後備屬於堆積，不由資源釋放。
        std::uint32_t cpu_page{}; // CUSTOM 堆積的 D3D12_CPU_PAGE_PROPERTY（1 不可存取、2 write-combine、3 write-back）。
        // UMA 上 CPU 可見的 CUSTOM 堆積同時具備 UPLOAD（GPU 使用前更新）與 READBACK（GPU 寫入後回寫）語意。
        // 這兩個語意只屬於緩衝：CPU 可見堆積上的紋理版面不透明，內容經 Write／ReadFromSubresource 存取，見 cpu_texture()。
        bool uploads() const {return dimension==1 && (heap_type==2 || (heap_type==4 && cpu_page>1));}
        bool reads_back() const {return dimension==1 && (heap_type==3 || (heap_type==4 && cpu_page>1));}
        bool cpu_texture() const {return dimension!=1 && heap_type==4 && cpu_page>1;}
        // 零複製：CPU 後備與 GPU 緩衝是同一段宿主記憶體，GPU 直接讀取客體寫入的資料、GPU 寫入直接對客體可見，
        // 不做重播上傳與讀回。host_mapping 非零表示客體映射屬於此資源（committed），釋放時撤除。
        bool host_shared{};std::uint64_t host_mapping{};
        // 零複製讀回資源最近一次 GPU 寫入所屬提交的完成旗標：Map 時尚未完成就先等 GPU（與原本 Map 時讀回的語義相同）。
        std::shared_ptr<const std::atomic<bool>> gpu_writes;
        // 非同步提交時，最近一次寫入此讀回資源的 ExecuteCommandLists 排入序號（D3D12Submitter::queued）：客體呼叫在提交執行緒
        // 重播前就返回，gpu_writes 尚未設定；Map 先等提交執行緒完成到此序號（只等這一批，不清空整個佇列）。
        std::uint64_t submit_ticket{};
        bool placed{}; // 位於程式建立的堆積內（記憶體算在堆積）；只供 X64ARM_TRACE_D3D12_MEMORY 分類。
        // 只有保留資源需要對映索引與磚別名。一般資源無須建立兩個空容器或保存別名狀態。
        std::unique_ptr<TileStorage> reserved;
        ResourceLife life;
        // 後端物件建立後不再更換、GPU 使用前也不必上傳影子：描述元翻譯一次後可一直沿用。
        bool stable_view() const {return gpu && (dimension!=1 || (!reserved && (!uploads() || host_shared)));}
        std::uint64_t cpu_address(std::uint64_t offset)const{
            if(cpu)return cpu+offset;
            if(reserved){
                const auto& tiles=reserved->cpu_tiles;
                if(const auto it=tiles.find(static_cast<std::uint32_t>(offset/65536));it!=tiles.end())return it->second+offset%65536;
            }
            return 0;
        }
    };
    // 值初始化後位元全為零的元素陣列，直接以系統零頁承載：建立時不逐項填值，沒寫過的分頁不占實體記憶體。
    // 描述元堆常以上限大小建立（百萬項）而只用到一部分；小陣列仍由一般配置承接。
    template<class T> class ZeroPageArray {
        std::shared_ptr<void> pages_;std::size_t count_{};
    public:
        ZeroPageArray()=default;
        explicit ZeroPageArray(std::size_t count):count_(count){
            if(!count)return;const auto bytes=count*sizeof(T);
            pages_=bytes>=65536?detail::host_anonymous_pages(bytes):std::shared_ptr<void>(std::calloc(count,sizeof(T)),[](void* value){std::free(value);});
            if(!pages_)throw std::bad_alloc{};
        }
        ZeroPageArray(ZeroPageArray&& other) noexcept:pages_(std::move(other.pages_)),count_(std::exchange(other.count_,0)){}
        ZeroPageArray& operator=(ZeroPageArray&& other) noexcept {std::swap(pages_,other.pages_);std::swap(count_,other.count_);return *this;}
        ~ZeroPageArray(){for(std::size_t i=0;i<count_;++i)std::destroy_at(&(*this)[i]);}
        std::size_t size() const noexcept {return count_;}
        T& operator[](std::size_t index) const noexcept {return static_cast<T*>(pages_.get())[index];}
    };
    // 描述元鏡像值快取：SRV／UAV 建立時配置，複製描述元時一併共用。編碼執行緒第一次算出的鏡像值（貼圖 ID、緩衝位址＋長度）
    // 連同當時的後端資源記下，之後同一份描述元被複製到著色器可見堆積時直接沿用，不再逐項呼叫 graphics_descriptor。
    // 發布前只由編碼執行緒讀寫（描述元複製只複製 shared_ptr）。published 設定後內容不再改變，複製描述元的執行緒可直接讀取，
    // 把翻譯結果寫進目的鏡像（見 d3d12_write_mirror）；只有 Resource::stable_view 的資源才發布，alive 為假時不可再用。
    struct MirrorCache {std::uint64_t resource{};bool valid{},uav{};std::uint64_t texture{},texture_meta{};std::array<std::uint64_t,2> buffer{};std::shared_ptr<void> keep;
        std::shared_ptr<const std::atomic<bool>> alive;std::atomic<bool> published{};};
    // 著色器可見堆積每個槽位一個位元組：pending＝待更新；ordered＝有依命令順序的改寫尚未在 GPU 完成；
    // 其餘位元（每筆 posted）＝已取出、編碼執行緒尚未寫入鏡像的更新數。三者皆無時，鏡像內容等於槽位目前的描述元，
    // 寫入槽位的執行緒可以直接改寫鏡像；否則必須標記待更新，由重播依序處理，避免較舊的更新晚到而蓋掉新值。
    // 編碼執行緒的工作可能比堆積活得久，因此由雙方共同持有。
    struct SlotStates {
        static constexpr std::uint8_t pending=1,ordered=2,posted=4,crowded=0xf0;
        std::shared_ptr<std::uint8_t[]> bytes;std::size_t count{};
        bool empty() const noexcept {return !count;}
        std::uint8_t& operator[](std::size_t index) const noexcept {return bytes.get()[index];}
        void assign(std::size_t size,std::uint8_t value){bytes=std::shared_ptr<std::uint8_t[]>(new std::uint8_t[size]);std::memset(bytes.get(),value,size);count=size;}
    };
    // 可直接寫入的鏡像內容（鏡像 0、1、3）。編碼執行緒把鏡像填成空描述元之後才發布位址；empty 為空貼圖項目的值。
    struct MirrorBytes {std::atomic<std::uint8_t*> textures{},buffers{},typed{};std::atomic<std::uint64_t> empty{};};
    // 描述元複製共用不可變的 view／sampler，鏡像值的生命週期也由同一份資料承接。
    // CBV 與空描述元直接放在槽內，毋須額外配置，也不搬移完整 GraphicsView。
    struct DescriptorData : std::enable_shared_from_this<DescriptorData> {
        GraphicsView view;
        std::shared_ptr<GraphicsSampler> sampler;
        // UAV 計數器：pCounterResource 物件與 CounterOffsetInBytes，綁定時解析成後端資源（計數器由 GPU 寫入）。
        std::uint64_t counter{},counter_offset{};
        mutable std::optional<MirrorCache> mirror;
    };
    struct Descriptor {
        enum class Type {Empty,Constant,Shader,Unordered,Sampler,Target,Depth} type{Type::Empty};
        std::uint32_t size{};std::uint64_t resource{},address{};std::shared_ptr<const DescriptorData> data;
        const GraphicsView& view() const noexcept {static const GraphicsView empty;return data?data->view:empty;}
        std::shared_ptr<GraphicsSampler> sampler() const noexcept {return data?data->sampler:nullptr;}
        std::shared_ptr<MirrorCache> mirror() const noexcept {return data && data->mirror?std::shared_ptr<MirrorCache>(data,&*data->mirror):nullptr;}
    };
    // shader-visible CBV_SRV_UAV 堆積另有 GPU 鏡像供描述元表（bindless）使用：mirrors[0] 每項 8 位元組資源 ID，
    // mirrors[1] 每項 16 位元組緩衝位址＋長度；dirty 標記可能變更 SRV／UAV 投影的項目。
    struct Heap {
        std::uint32_t type{},count{};bool visible{};std::uint64_t cpu{},gpu{};ZeroPageArray<Descriptor> descriptors;
        // 數值槽只保存空描述元與可完整編碼的 CBV。零代表須讀取持有資源參照的槽。
        std::vector<std::uint64_t> local_descriptor_words;
        std::span<std::uint64_t> descriptor_words;
        // 只有可作 CPU 複製來源的堆積分配版本；寫入者在描述元鎖內發布。
        std::vector<std::uint64_t> source_generations;
        // mirrors[2]：UAV 計數器（每項 16 位元組：計數器緩衝位址＋長度），只在描述元表／堆積的 UAV 使用計數器時建立（counter_mirror）。
        // mirrors[3]：型別化緩衝表（每項 16 位元組：資源 ID、殘餘元素位移、元素數），只在著色器有型別化緩衝的描述元陣列時建立（typed_mirror）。
        std::array<std::shared_ptr<GraphicsResource>,4> mirrors;std::array<std::vector<std::uint8_t>,4> shadow;bool counter_mirror{},typed_mirror{};
        // dirty_chunks：每 64 項一個位元的待更新區塊點陣，寫入方以原子 OR 設定（worker 上的描述元建立／複製不取鎖）；
        // 鏡像更新（重播，全停下）依區塊順序取出待更新項目，等同排序後的清單。
        // dirty_summary：每 64 個區塊一個位元的摘要（寫入方在區塊位元之後設定）。重播每次綁定描述元表都可能更新鏡像，
        // 原本只要 any_dirty 就掃描全部區塊（百萬項的堆積約 1.6 萬個字組；worker 錄製下一幀時幾乎一直有新描述元）。
        // shadow 與 keep 只供沒有編碼執行緒時的重播使用，用到才配置。
        std::vector<std::shared_ptr<void>> keep;SlotStates dirty;std::shared_ptr<MirrorBytes> direct;std::vector<std::uint64_t> dirty_chunks,dirty_summary;bool any_dirty{};
        // CBV 也寫入緩衝鏡像（位址＋大小）：只有直接索引堆積（SM6.6）或 CBV 描述元表第一次綁定本堆積時才開啟，
        // 開啟時整個堆積標為待更新；之後數值槽的 CBV／空描述元寫入也標記（見 d3d12_try_write_word）。取樣器堆積的鏡像 0 為取樣器資源 ID。
        bool constant_mirror{};
        // 編碼執行緒模式（D3D12DrawPool）：鏡像項目由編碼執行緒計算並直接寫入，view 保留物件放在共享向量（排入的工作一併持有）。
        std::shared_ptr<ZeroPageArray<std::shared_ptr<void>>> posted_keep;
        // 編碼執行緒模式的 CBV_SRV_UAV 堆積：鏡像建立時整份填成空描述元，這裡以每項一個位元記下目前不是空描述元的項目；
        // 從未寫過或已清空的項目待更新時直接略過，不必逐項建立更新資料（百萬項堆積第一次綁定的暫存量很大）。
        std::vector<std::uint64_t> mirrored;
        // 引擎自行更換底層緩衝（保留緩衝重新組合）而重新解析的項目：先前的在途命令仍可能讀同一項，須依命令順序改寫，不能直接寫入鏡像。
        // ordered_inflight：已排入依序改寫、GPU 尚未完成的項目；完成前同一項的後續更新也要依序，否則先直寫的新值會被較晚執行的改寫蓋掉。
        std::vector<std::uint32_t> ordered;
        // 每個鏡像項目目前解析到哪個保留緩衝（TileStorage::tag，0＝其他）；第一次用到時才配置，換緩衝時掃描 [0, mirror_tag_end)。
        std::vector<std::uint32_t> mirror_tags;std::uint32_t mirror_tag_end{};
        std::vector<std::pair<std::uint32_t,std::shared_ptr<const std::atomic<bool>>>> ordered_inflight;
    };
    struct Range {std::uint32_t type{},count{},base{},space{},offset{};};
    // visibility：D3D12_SHADER_VISIBILITY（0＝全部階段、1＝VS、5＝PS…）。同一暫存器可由不同可見度的根參數各自提供（例如 VS 與 PS 各有 b6）。
    struct Parameter {std::uint32_t type{},reg{},space{},values{},visibility{};std::vector<Range> ranges;};
    // desc：graphics_sampler 的 52 位元組取樣器結構，離散取樣器超出槽位時供著色器建成常數取樣器（GraphicsStaticSampler）。
    struct StaticSampler {std::uint32_t reg{},visibility{};std::shared_ptr<GraphicsSampler> sampler;std::uint32_t space{};std::array<std::uint8_t,52> desc{};};
    // serial：建立時配發、不重用的序號（客體物件位址會被重用），綁定計畫以它核對根簽章。
    struct RootSignature {bool allow_stream_output{};std::vector<Parameter> parameters;std::vector<StaticSampler> samplers;std::uint64_t serial{};};
    struct Pipeline {
        bool compute{};std::uint64_t root{};std::shared_ptr<GraphicsShader> shader,pixel,geometry,hull,domain;
        // mesh 管線（PSO 串流子物件 24／25）：mesh 取代 VS（shader 為空），amplification 可省略。
        std::shared_ptr<GraphicsShader> mesh,amplification;
        std::vector<GraphicsElement> layout;std::vector<std::uint8_t> blend,depth,raster;std::uint32_t sample_mask{UINT32_MAX};
        // 建立時配發、不重用的序號（客體物件位址會被重用）：繪製以 GraphicsDraw::pipeline_serial 傳給後端快取管線。
        std::uint64_t serial{};
        // 各階段的綁定計畫，以 D3D12_SHADER_VISIBILITY 為索引（0＝compute）；第一次綁定時建立。
        std::array<std::shared_ptr<const D3D12BindPlan>,8> plans;
    };
    // views：錄製時即解析的 RTV／DSV（D3D12 於呼叫當下讀取 CPU 描述元）。
    // 命令參數：多數命令不超過 8 個，內建儲存免堆積配置（錄製在客體執行緒上，每幀數萬個命令）；超過時改用堆積。
    class Values {
        std::array<std::uint64_t,8> inline_{};std::vector<std::uint64_t> heap_;std::uint32_t size_{};
    public:
        Values()=default;
        Values(std::initializer_list<std::uint64_t> list){for(const auto value:list)push_back(value);}
        Values& operator=(std::initializer_list<std::uint64_t> list){clear();for(const auto value:list)push_back(value);return *this;}
        void reserve(std::size_t count){if(count>inline_.size())heap_.reserve(count);}
        void push_back(std::uint64_t value){
            if(heap_.empty() && size_<inline_.size()){inline_[size_++]=value;return;}
            if(heap_.empty())heap_.assign(inline_.begin(),inline_.begin()+size_);
            heap_.push_back(value);++size_;
        }
        std::size_t size()const noexcept{return size_;}
        bool empty()const noexcept{return !size_;}
        const std::uint64_t* data()const noexcept{return heap_.empty()?inline_.data():heap_.data();}
        std::uint64_t operator[](std::size_t index)const noexcept{return data()[index];}
        const std::uint64_t* begin()const noexcept{return data();}
        const std::uint64_t* end()const noexcept{return data()+size_;}
        void clear()noexcept{size_=0;heap_.clear();}
    };
    // op 指向靜態字串（服務描述表的方法名稱或字面常數），錄製時不配置。
    struct Command {std::string_view op;Values values;std::vector<std::uint8_t> data;std::vector<GraphicsView> views;};
    // 提交快照：第一次 ExecuteCommandLists 把錄製內容移入共用唯讀快照（再次提交同一清單共用它），Reset 時捨棄。
    // 提交執行緒只讀快照，客體在 ExecuteCommandLists 返回後即可重設並重新錄製同一清單。
    // readback_targets：錄製時記下的複製目的中屬於 CPU 讀回資源者（READBACK 等），提交排入時標上序號。
    struct Program {std::uint32_t type{};std::vector<Command> commands;std::vector<D3D12Replay> callbacks;std::vector<std::uint64_t> readback_targets;};
    struct List {std::uint32_t type{};std::uint64_t allocator{},root_buffer{};bool open{true},invalid_recording{};std::vector<Command> commands;std::vector<D3D12Replay> callbacks;
        std::vector<std::uint64_t> readback_targets;std::shared_ptr<const Program> submitted;
        // BeginRenderPass 的 RESOLVE 結束存取：EndRenderPass 時依序排入。
        std::vector<Command> pass_end;bool in_pass{};};
    bool guest_root_recording{};
    // 重設清單時交出的提交快照：客體通常等 fence 完成才 Reset，提交執行緒早已放掉它的參照，快照（每幀數千個命令）
    // 會在客體執行緒上解構。有提交執行緒時改移到這裡，由提交執行緒每完成一件工作後釋放。
    std::mutex retired_mutex;std::vector<std::shared_ptr<const Program>> retired_programs;
    struct IndirectArgument {std::uint32_t type{},index{},offset{},count{},size{};};
    struct CommandSignature {std::uint32_t stride{},operation{};std::uint64_t root{};std::vector<IndirectArgument> arguments;};
    std::map<std::uint64_t,CommandSignature> signatures;
    // 共用控制代碼持有圖形物件的一份 COM 參照。控制代碼關閉時沒有客體呼叫環境，先記下，由下一次完整的裝置呼叫走客體 Release 歸還。
    struct ShareReleases {std::mutex mutex;std::vector<std::uint64_t> objects;std::atomic<bool> pending{};};
    struct Share {
        std::uint64_t object{};bool sync{};std::shared_ptr<ShareReleases> releases;
        Share(std::uint64_t shared,bool synchronization,std::shared_ptr<ShareReleases> list):object(shared),sync(synchronization),releases(std::move(list)){}
        Share(const Share&)=delete;Share& operator=(const Share&)=delete;
        ~Share(){try{const std::lock_guard lock(releases->mutex);releases->objects.push_back(object);releases->pending.store(true,std::memory_order_release);}catch(...){}}
    };
    std::shared_ptr<ShareReleases> share_releases=std::make_shared<ShareReleases>();
    std::map<std::u16string,std::weak_ptr<Share>> named_shares; // 只在本程序內可見
    std::unordered_set<std::uint64_t> shareable; // 以 SHARED 旗標建立的 fence、堆積與 committed 資源
    // SetEventOnMultipleFenceCompletion：remaining 為還要達成的 fence 數（ANY 為 1），歸零時設定事件一次。
    struct FenceGroup {std::uint64_t event{};std::uint32_t remaining{};};
    struct Fence {
        std::uint32_t flags{}; // D3D12_FENCE_FLAGS（建立時給定）
        std::atomic<std::uint64_t> value{};
        // 已由提交執行緒依序重播（提交給 GPU）的最大 Signal 值；GPU 尚未完成時 value 仍較小。Queue.Wait 以此放行（見 Queue.Wait）。
        std::atomic<std::uint64_t> submitted{};
        // 診斷（執行緒傾印）：程式要求過的最大 Signal 值與 GetCompletedValue 查詢次數；requested 大於 value 且久未前進＝有 Signal 沒完成。
        std::atomic<std::uint64_t> requested{},queries{};
        std::vector<std::pair<std::uint64_t,std::uint64_t>> events;GpuEventDelivery delivery;
        std::vector<std::pair<std::uint64_t,std::shared_ptr<FenceGroup>>> groups;
        std::vector<std::pair<std::uint64_t,std::shared_ptr<std::atomic<bool>>>> waits;
        // 有佇列在使用獨立上傳通道之後對它發出過 Signal：等它的其他佇列不能只靠提交順序（見 Queue.Wait）。
        std::atomic<bool> upload_lane{};
    };
    struct Device {
        std::shared_ptr<NativeOpenGlContext> native;
        std::uint32_t level{0xc000};
        std::shared_ptr<D3D12DrawPool> pool;
        NativeGraphics::MeshSupport mesh_support{NativeGraphics::MeshSupport::None};
        std::shared_ptr<GraphicsResource> zero_tiles; // 尚無任何磚對映的保留緩衝共用的全零緩衝（只讀）。
    };
    // external：OpenExistingHeapFromAddress 直接使用應用程式的 VirtualAlloc 記憶體，釋放堆積時不歸還。
    // host／host_bytes：零複製 CPU 可見堆積的宿主記憶體與客體映射範圍；placed 緩衝以其中的對應範圍建立 GPU 別名。
    // gpu：GPU 專用 heap（DEFAULT／CUSTOM NOT_AVAILABLE）的後端記憶體，placed 資源依偏移共用（別名）。
    struct MemoryHeap {std::uint64_t size{},cpu{};std::uint32_t type{},cpu_page{};std::vector<std::uint8_t> desc;bool external{};std::shared_ptr<void> host;std::span<std::uint8_t> host_bytes;std::shared_ptr<GraphicsHeap> gpu;
        // 整個堆積宿主分頁的零複製後端緩衝（第一次需要時建立）：保留緩衝對映到這個 UPLOAD 堆積的磚，以它為來源做 GPU 複製。
        std::shared_ptr<GraphicsResource> host_alias;bool host_alias_tried{};
        // GPU 專用堆積被保留緩衝對映時才建立的宿主分頁（實體記憶體在第一次寫入或 GPU 使用時才占用）。
        std::shared_ptr<void> tile_pages;};
    // UpdateTileMappings／CopyTileMappings 解析後的後端對映：呼叫當下快照（客體陣列之後可能改變），依佇列順序套用；每個 heap 一批。
    // aliases：對映到的 heap 磚仍被另一個保留緩衝對映著（共用磚）時，套用對映前要先交給後端的 graphics_tile_alias_copy（目的磚、來源資源、來源磚）。
    struct TileAlias {std::uint32_t tile{};std::shared_ptr<GraphicsResource> source;std::uint32_t source_tile{};std::uint64_t object{};bool host{};};
    // object／cpu_tiles：保留資源物件與這次對映造成的 UPLOAD 堆積磚變動（磚序號 → 客體位址，0 表示不再對映到 UPLOAD 堆積）。
    struct TileUpdate {std::shared_ptr<GraphicsResource> resource;std::vector<std::pair<std::shared_ptr<GraphicsHeap>,std::vector<GraphicsTileMapping>>> batches;std::vector<TileAlias> aliases;
        std::uint64_t object{};std::vector<std::pair<std::uint32_t,std::uint64_t>> cpu_tiles;std::uint32_t other_tiles{};
        // host_capable 的保留緩衝：各磚的宿主分頁（空指標＝解除對映）；host_failed 表示有磚沒有可用的宿主分頁，須改回整塊配置。
        bool host_capable{},host_failed{};std::vector<std::pair<std::uint32_t,TileStorage::HostTile>> host_tiles;};
    std::set<std::uint64_t> cpu_tiled; // cpu_tiles 非空的保留資源
    // heap 磚目前（最後一次）被哪個保留資源的哪塊磚對映：（heap 物件、heap 磚）→（資源、磚）。使用前以該資源現有的對映核對是否仍有效。
    std::map<std::pair<std::uint64_t,std::uint64_t>,std::pair<std::uint64_t,std::uint32_t>> tile_holders;
    // 查詢堆積：TIMESTAMP 存 GPU 時戳；OCCLUSION 每個索引記錄共用 visibility 緩衝內的一段，期間每次繪製各佔一格。
    struct QueryHeap {
        std::uint32_t type{},count{};std::vector<std::uint64_t> timestamps;
        // TIMESTAMP 以非同步取樣（命令緩衝完成時填值），不在重播中等 GPU；值就緒後同步寫回 timestamps。
        std::vector<std::shared_ptr<const GraphicsTimestampFuture>> futures;
        struct Occlusion {std::shared_ptr<GraphicsResource> buffer;std::uint32_t slots{},first{};};std::vector<Occlusion> occlusion;
    };
    // 翻轉模型交換鏈：背景緩衝為裝置上的 D3D12 資源，呈現由獨立 Metal context 接手。
    struct SwapChain {
        std::uint64_t queue{},device{},window{},factory{};std::vector<std::uint64_t> buffers;std::shared_ptr<NativeOpenGlContext> native;
        std::uint32_t width{},height{},format{},flags{},index{},interval{};std::uint64_t frames{};std::vector<std::uint8_t> desc1;
        // GetFrameStatistics：最後一次 Present 的時刻，以及顯示更新率（查詢在 worker 上執行，不能碰視窗後端，因此於建立與 ResizeBuffers 時取得）。
        std::uint64_t present_ticks{};std::uint32_t refresh_numerator{60},refresh_denominator{1};
        // IDXGISwapChain1～4 的狀態：全螢幕描述（DXGI_SWAP_CHAIN_FULLSCREEN_DESC，建立時給定）、背景色（DXGI_RGBA）、旋轉、
        // 來源大小（預設為緩衝大小，ResizeBuffers 時重設）與最大幀延遲（可等待交換鏈預設 1）。
        std::array<std::uint8_t,20> fullscreen{};std::array<std::uint8_t,16> background{};
        std::uint32_t rotation{1},source_width{},source_height{},latency{1};
        // 幀延遲等待物件（DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT）：號誌狀態的 identity；每幀 GPU 完成後釋放一格。
        std::uint64_t latency_identity{};
        // 依 DXGI 契約，最大幀延遲（預設 3，可等待交換鏈依 SetMaximumFrameLatency）限制的是「已 Present、GPU 尚未完成」的幀數，
        // 不是提交執行緒尚未編碼的幀數。每個在途幀一個紀錄：提交執行緒編碼 Present 後掛上 GPU 完成旗標；以提交鎖保護。
        struct InflightFrame {bool encoded{};std::shared_ptr<const std::atomic<bool>> gpu;};
        std::deque<std::shared_ptr<InflightFrame>> inflight;
    };
    // 物件、資源、命令清單與管線表每次服務呼叫或每次繪製都會查詢（數萬筆時 std::map 樹狀查找以快取未命中為主）：改雜湊表。
    // 沒有依序走訪；元素參照在重新雜湊後仍有效（重播的資源指標快取依此），只在建立／釋放時增刪。
    std::unordered_map<std::uint64_t,Object> objects=reserved<Object>(1U<<16);
    // 同一個橋接層在圖形鎖內依序配置客體表頭，釋放後不重用身分。
    std::uint64_t next_header{},header_end{};
    // 錄製槽不進入提交快照。只保留少量已脫離清單的緩衝，下一次使用前清零。
    std::array<std::uint64_t,8> free_recordings{};
    std::size_t free_recording_count{};
    std::map<std::uint64_t,Device> devices;std::unordered_map<std::uint64_t,Resource> resources=reserved<Resource>(1U<<15);std::map<std::uint64_t,Heap> heaps;
    // 綁定計畫依（著色器、根簽章序號、可見度）共用；計畫由管線持有，這裡只留弱參考，累積過多時移除失效者。
    std::map<std::tuple<const GraphicsShader*,std::uint64_t,std::uint32_t>,std::weak_ptr<const D3D12BindPlan>> bind_plans;std::size_t bind_plan_limit{4096};
    std::map<std::uint64_t,RootSignature> roots;std::unordered_map<std::uint64_t,Pipeline> pipelines=reserved<Pipeline>(1U<<13);std::unordered_map<std::uint64_t,List> lists=reserved<List>(1U<<10);
    std::map<std::uint64_t,std::pair<std::uint32_t,std::uint32_t>> queue_priorities; // ID3D12CommandQueue1：{行程內, 全域}，未設定時 {NORMAL, DEFAULT}。
    std::map<std::uint64_t,std::shared_ptr<Fence>> fences;std::map<std::uint64_t,std::vector<std::uint8_t>> blobs;std::map<std::uint64_t,std::uint32_t> queues;std::map<std::uint64_t,SwapChain> swaps;
    std::map<std::uint64_t,MemoryHeap> memory_heaps;std::map<std::uint64_t,QueryHeap> query_heaps;
    // 遮蔽查詢共用的 visibility 緩衝：各查詢依序取用其中連續的格子，用完換新的一塊（舊的由仍引用它的查詢持有）。
    // 相鄰查詢因此落在同一塊緩衝，後端可留在同一個繪製 pass 內只換位移；每個查詢各用一塊時每次查詢都得另開一個 pass。
    struct OcclusionArena {std::shared_ptr<GraphicsResource> buffer;std::uint32_t used{};} occlusion_arena;
    // 非同步提交：ExecuteCommandLists 不等 GPU，記錄各佇列最近一次提交的完成旗標與待讀回資源（READBACK 堆積）。
    // Queue.Signal 遇到未完成的提交時登記待完成訊號，由 poll_d3d12（客體等待輪詢、GetCompletedValue、
    // SetEventOnCompletion）在 GPU 完成後依序讀回、設定 fence 值並觸發事件。
    // 寫入 CPU 端目的地（READBACK 堆積）的時間戳：重播時先寫暫定值，佇列下一次 Signal 生效前補上 GPU 實際值。
    struct TimestampWrite {std::uint64_t address{};std::vector<std::shared_ptr<const GraphicsTimestampFuture>> futures;};
    struct QueueState {
        std::shared_ptr<const std::atomic<bool>> done;std::vector<std::uint64_t> readbacks;std::vector<TimestampWrite> timestamp_writes;
        // 複製佇列的獨立上傳通道（見 ExecuteCommandLists 重播）：done 是否屬於通道、是否用過通道，以及本佇列等待中、
        // GPU 尚未到達的其他佇列 fence 值（到達前不能使用通道）。
        bool lane{},lane_used{};std::vector<std::pair<std::shared_ptr<Fence>,std::uint64_t>> lane_blocks;
    };
    std::map<std::uint64_t,QueueState> queue_states;
    // 管線庫：名稱對應已儲存的 PSO（持有參照）；由序列化資料還原的名稱沒有現存 PSO（值為 0），載入時依呼叫端描述重新建立。
    std::map<std::uint64_t,std::map<std::u16string,std::uint64_t>> libraries;
    std::mutex library_mutex; // worker 查詢與加入名稱時互斥（持共用映射鎖）；協調者在獨占映射鎖或全停下存取，不必再取。
    std::map<Kind,std::uint64_t> tables;
    std::uint64_t next_address{UINT64_C(0x0000100000000000)},next_descriptor{UINT64_C(0x0000700000000000)};
    std::shared_ptr<void> descriptor_arena;
    std::uint64_t descriptor_arena_address{},next_guest_descriptor{X64ARM_D3D12_DESCRIPTOR_ARENA_HANDLE};
    // 緩衝 GPU 位址 → 資源（位址單調遞增、不重用）；資源釋放後的失效項目於查詢時清除。
    std::map<std::uint64_t,std::uint64_t> addresses;
    // 位址查找快取：每個緩衝從 64 KiB 對齊的唯一位址開始、互不重疊也不重用，同一個 64 KiB 區塊只屬於一個資源。
    // 以區塊編號直接對應最近解析出的資源（含節點指標，命中時不再查雜湊表），結果與 addresses 的樹狀查找相同
    // （電馭判客 Benchmark 重播約 15% 時間花在 addresses 與 resources 的查找）。資源從 resources 刪除前以
    // forget_address_hits 清除指向它的項目，unordered_map 的節點指標在刪除前不失效。只在持圖形鎖時讀寫；
    // granule 存區塊編號＋1，0 為空。
    struct AddressHit {std::uint64_t granule{},object{};const Resource* resource{};};
    std::array<AddressHit,4096> address_hits{};
    void forget_address_hits(const Resource& resource){
        if(!resource.address)return;
        const auto first=resource.address>>16,last=(resource.address+std::max<std::uint64_t>(resource.width,1)-1)>>16;
        for(auto granule=first;granule<=last && granule-first<address_hits.size();++granule)
            if(auto& hit=address_hits[granule&(address_hits.size()-1)];hit.resource==&resource)hit={};
    }
    // CPU 與 GPU handle 範圍各登錄一筆，直接指向位址穩定的堆積節點；釋放時先移除兩個索引。
    std::map<std::uint64_t,Heap*> descriptor_ranges;
    static std::uint64_t next_descriptor_epoch() noexcept {
        static std::atomic<std::uint64_t> epoch{};
        return epoch.fetch_add(1,std::memory_order_relaxed)+1;
    }
    std::uint64_t descriptor_epoch{next_descriptor_epoch()};
    std::set<std::string> reported;
    // worker 上的 D3D12 服務產生的程序事件，下一次協調者端 D3D12 呼叫時併入 module_events。
    // notes_mutex 保護 reported 與 worker_notes：命令清單錄製在 worker 上不持圖形鎖，可能同時回報未支援方法。
    DiagnosticEvents worker_notes;std::mutex notes_mutex;
    // 描述元項目的分段鎖：worker 上的建立／複製與錄製讀取不持圖形鎖，應用程式可能把相同內容並行寫入同一槽，
    // 描述元含共享指標，寫入在鎖內交換、讀取在鎖內複製（重播在全停下直接存取）。
    // 臨界區段只有一次描述元複製／交換：用自旋鎖（std::mutex 競爭時進核心，實測錄製讀 RTV 平均 13 µs）。
    struct alignas(64) DescriptorSpin {
        std::atomic<bool> held{false};
        void lock() noexcept {while(held.exchange(true,std::memory_order_acquire))while(held.load(std::memory_order_relaxed)){
#if defined(__aarch64__)
            __asm__ volatile("yield");
#endif
        }}
        void unlock() noexcept {held.store(false,std::memory_order_release);}
    };
    std::array<DescriptorSpin,256> descriptor_stripes;
    // 寫入完成後（已離開分段鎖）標記鏡像待更新：項目位元組、區塊位元、any_dirty 依序以原子操作設定；已標記者直接返回。
    // 重播在全停下讀取（ExecuteCommandLists 與 worker 並行的兩次嘗試都讓遊戲以 exit_code=3 中止，已撤回）。
    static void mark_dirty(Heap& heap,std::uint64_t index){
        if(heap.dirty.empty() || (std::atomic_ref<std::uint8_t>(heap.dirty[index]).load(std::memory_order_seq_cst)&SlotStates::pending))return;
        std::atomic_ref<std::uint8_t>(heap.dirty[index]).fetch_or(SlotStates::pending,std::memory_order_seq_cst);
        std::atomic_ref<std::uint64_t>(heap.dirty_chunks[index>>6]).fetch_or(std::uint64_t{1}<<(index&63U),std::memory_order_seq_cst);
        std::atomic_ref<std::uint64_t>(heap.dirty_summary[index>>12]).fetch_or(std::uint64_t{1}<<((index>>6)&63U),std::memory_order_seq_cst);
        std::atomic_ref<bool>(heap.any_dirty).store(true,std::memory_order_seq_cst);
    }
    // 連續範圍的批次標記（描述元複製）：項目位元組逐一設定，區塊／摘要位元每 64 項只做一次原子 OR，any_dirty 最後設定；
    // 順序與 mark_dirty 相同（項目→區塊→摘要→any_dirty），區塊的 seq_cst OR 一併發布前面的位元組寫入。多條執行緒同時
    // 寫描述元環時，原本每項 4 次 seq_cst 原子操作集中在共用的區塊／摘要字組上。
    static void mark_dirty_range(Heap& heap,std::uint64_t first,std::uint64_t count){
        if(heap.dirty.empty() || first>=heap.count)return;
        const auto end=std::min<std::uint64_t>(heap.count,first+std::min<std::uint64_t>(count,heap.count));
        bool any=false;
        for(auto index=first;index<end;){
            const auto word=index>>6;const auto stop=std::min<std::uint64_t>(end,(word+1)<<6);std::uint64_t bits=0;
            for(auto i=index;i<stop;++i){
                std::atomic_ref<std::uint8_t> flag(heap.dirty[i]);
                if(!(flag.load(std::memory_order_relaxed)&SlotStates::pending)){flag.fetch_or(SlotStates::pending,std::memory_order_relaxed);bits|=std::uint64_t{1}<<(i&63U);}
            }
            if(bits){
                std::atomic_ref<std::uint64_t>(heap.dirty_chunks[word]).fetch_or(bits,std::memory_order_seq_cst);
                std::atomic_ref<std::uint64_t>(heap.dirty_summary[word>>6]).fetch_or(std::uint64_t{1}<<(word&63U),std::memory_order_seq_cst);
                any=true;
            }
            index=stop;
        }
        if(any)std::atomic_ref<bool>(heap.any_dirty).store(true,std::memory_order_seq_cst);
    }
    // 逐項走訪時把需要標記的連續槽位合成一段；離開時（含例外）標記最後一段。
    struct DirtyRun {
        Heap* heap{};std::uint64_t first{},count{};
        explicit DirtyRun(Heap* target):heap(target){}
        DirtyRun(const DirtyRun&)=delete;DirtyRun& operator=(const DirtyRun&)=delete;
        void add(std::uint64_t index){if(count && first+count==index){++count;return;}flush();first=index;count=1;}
        void flush(){if(count==1)mark_dirty(*heap,first);else if(count)mark_dirty_range(*heap,first,count);count=0;}
        ~DirtyRun(){flush();}
    };
    DescriptorSpin& descriptor_lock(const Heap* heap,std::uint64_t index){return descriptor_stripes[((reinterpret_cast<std::uintptr_t>(heap)>>4)^index)&255U];}
    static void descriptor_written(Heap& heap,std::uint64_t index) noexcept {
        if(heap.source_generations.empty())return;
        std::atomic_ref generation(heap.source_generations[index]);
        generation.store(generation.load(std::memory_order_relaxed)+1,std::memory_order_release);
    }
    // 資源的 gpu／gpu_writes 共享指標：提交執行緒（持圖形鎖）與 worker 上不取圖形鎖的 Map、RTV／DSV 建立會同時存取，一律在此分段鎖內讀寫。
    DescriptorSpin& resource_lock(std::uint64_t object){return descriptor_stripes[((object>>4)^(object>>12))&255U];}
};
// D3D12 提交執行緒（X64ARM_D3D12_ASYNC_SUBMIT=0 關閉）：與實體驅動的提交執行緒相同，ExecuteCommandLists 只把命令清單快照排入
// 佇列就返回，重播（轉成 Metal 命令）在這條宿主執行緒持圖形鎖依序進行。客體執行緒不等重播，平行模式也不必為重播全停所有 worker
// （電馭判客 Benchmark 原本約三分之一時間全體停住等協調者重播）。Queue.Signal 同樣排入，在前面的重播之後掛上完成旗標；
// 同一佇列維持提交順序；等待未來 fence 的佇列讓出提交端，其他佇列仍可推進，避免跨佇列相依卡住生產端。
// 診斷用：最近一次被追蹤的 mesh 間接參數緩衝（見 X64ARM_TRACE_D3D12_MESH_INPUTS）。
std::atomic<const GraphicsResource*>& d3d12_traced_mesh_indirect() noexcept {static std::atomic<const GraphicsResource*> value{nullptr};return value;}
// 診斷（X64ARM_TRACE_D3D12_REPLAY=1）：重播時每種命令累計的次數與耗時，每 5 秒印一次區間值；相鄰兩次標記之間的時間算給前一個命令。
struct D3D12ReplayCost {
    static bool enabled(){static const bool value=std::getenv("X64ARM_TRACE_D3D12_REPLAY")!=nullptr;return value;}
    static std::uint64_t now(){return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
    struct Entry {std::uint64_t count{},ns{};};
    std::map<std::string,Entry,std::less<>> entries;Entry* current{};std::uint64_t started{},printed{};
    static D3D12ReplayCost& instance(){static thread_local D3D12ReplayCost value;return value;}
    void mark(std::string_view op){
        const auto time=now();if(current)current->ns+=time-started;
        current=nullptr;started=time;if(!printed)printed=time;
        if(op.empty()){if(time-printed>=5'000'000'000U)print(time);return;}
        auto found=entries.find(op);if(found==entries.end())found=entries.emplace(std::string(op),Entry{}).first;
        ++found->second.count;current=&found->second;
    }
    void print(std::uint64_t time){
        std::vector<std::pair<std::string,Entry>> sorted(entries.begin(),entries.end());std::sort(sorted.begin(),sorted.end(),[](const auto& a,const auto& b){return a.second.ns>b.second.ns;});
        std::uint64_t total=0;for(const auto& item:sorted)total+=item.second.ns;
        std::string text;for(const auto& [name,entry]:sorted)if(entry.count){char part[160];std::snprintf(part,sizeof(part)," %s:%llu:%llu",name.c_str(),static_cast<unsigned long long>(entry.count),static_cast<unsigned long long>(entry.ns/1000));text+=part;}
        std::fprintf(stderr,"[d3d12_replay] span_ms=%llu busy_ms=%llu%s\n",static_cast<unsigned long long>((time-printed)/1000000),static_cast<unsigned long long>(total/1000000),text.c_str());
        entries.clear();printed=time;
    }
};
struct D3D12Submitter {
    struct Job {
        std::array<std::uint64_t,4> arguments{};const WindowsServiceDescriptor* method{};
        std::vector<std::shared_ptr<const D3D12State::Program>> programs;
        std::shared_ptr<D3D12State::Fence> fence;
        std::shared_ptr<const std::atomic<bool>> dependency;
        std::uint64_t queue{},ticket{};
        double enqueued{}; // 時間線診斷：排入時刻。
        std::shared_ptr<D3D12State::SwapChain::InflightFrame> frame; // Present：編碼後掛上 GPU 完成旗標。
        std::shared_ptr<const D3D12State::TileUpdate> tiles; // ApplyTileMappings：排在同佇列先前工作之後套用的分塊對映。
        bool copy_queue{}; // Queue.Wait：等待的一方是複製佇列。
    };
    std::mutex mutex;std::condition_variable wake,idle;std::deque<Job> jobs;
    std::uint64_t queued{},done{},finished{};std::set<std::uint64_t> completed;unsigned pending_waits{};bool stopping{};
    bool ticket_complete(std::uint64_t ticket) const {return ticket<=done || completed.contains(ticket);}
    // 呼叫端持 mutex；只讀原子相依，不在提交鎖內取圖形鎖。
    auto runnable(){
        std::set<std::uint64_t> blocked;
        for(auto it=jobs.begin();it!=jobs.end();++it){
            if(blocked.contains(it->queue))continue;
            if(!it->dependency || it->dependency->load(std::memory_order_acquire))return it;
            blocked.insert(it->queue);
        }
        return jobs.end();
    }
    // 呼叫端持 mutex。佇列中只剩被相依擋住的工作（等客體之後才會發出的 fence）、且沒有工作正在重播：提交端要等客體推進才會動。
    // 協調者此時若繼續等提交端（清空佇列、在途 Present 上限、等工作票），客體就發不出那個 fence，雙方互等（電馭叛客啟動卡死）。
    bool stalled(){return !jobs.empty() && queued-finished==jobs.size() && runnable()==jobs.end();}
    // 已排入、尚未完成的 Present（在 mutex 內增減）：超過 DXGI 預設的最大幀延遲 3 時，客體 Present 先等。
    unsigned presents{};
    // Queue.Signal 從排入到發布 gpu_signals_ 都算待處理，涵蓋等待端已停駐而提交執行緒尚未登記通知的區間。
    std::atomic<std::size_t> pending_signals{};
    std::shared_ptr<SharedWake> notify;std::shared_ptr<GpuSignalWake> local_wake;pthread_t thread{};bool started{};
    // 診斷（X64ARM_TRACE_D3D12_SUBMIT）：提交執行緒處理工作與等圖形鎖的時間、各類工作數，以及客體端等在途 Present、
    // 等佇列上限與等佇列清空的時間（奈秒）；提交執行緒每 5 秒於 stderr 列出區間差。
    struct Stats {std::atomic<std::uint64_t> busy{},lock{},executes{},lists{},signals{},presents{},present_wait{},enqueue_wait{},drain_wait{},
        draws{},table_entries{},bind_steps{},bind_resolved{},upload_steps{},uav_clears{},uav_clear_bytes{},texture_copies{};
        // 前端每次繪製的分段時間（奈秒累計）：VS 綁定、PS 綁定、其餘設定、狀態池複製（含等池格）、排入編碼執行緒；
        // replay 為整批命令重播（不含等提交工作）。
        std::atomic<std::uint64_t> draw_vs{},draw_ps{},draw_setup{},draw_fill{},draw_post{},draw_fill_wait{},replay{};
        std::atomic<std::uint64_t> copy_skipped{},copy_written{};
        // 描述元表鏡像更新：次數、處理的項目數與時間（奈秒，含在各階段綁定時間內）。
        std::atomic<std::uint64_t> mirror{},mirror_calls{},mirror_items{},mirror_direct{};
        // 未能直寫、仍由重播處理的項目：常數、空、未發布（後端資源固定／不固定）、已發布但槽位有在途更新。
        std::array<std::atomic<std::uint64_t>,5> mirror_kinds{};} stats;
    static bool tracing(){static const bool on=std::getenv("X64ARM_TRACE_D3D12_SUBMIT")!=nullptr;return on;}
    static std::uint64_t now_ns(){return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
    // 長幀診斷：X64ARM_TRACE_STALLS=<毫秒門檻>（未設定時關閉）時，單次客體等待或提交執行緒的單一工作超過門檻就輸出 slow_service 格式的一行。
    static std::uint64_t stall_us(){static const std::uint64_t value=[]()->std::uint64_t{const auto* text=std::getenv("X64ARM_TRACE_STALLS");
        return text?std::max<std::uint64_t>(1,std::strtoull(text,nullptr,10))*1000:0;}();return value;}
    static bool timed(){return tracing() || stall_us();}
    static void stall(const char* name,std::uint64_t start){
        if(!start || !stall_us())return;const auto us=(now_ns()-start)/1000;if(us<stall_us())return;
        const auto now=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        std::fprintf(stderr,"slow_service pid=%d thread=0 duration_us=%llu end_unix_us=%lld name=stall:%s\n",static_cast<int>(::getpid()),
            static_cast<unsigned long long>(us),static_cast<long long>(now),name);
    }
    ~D3D12Submitter(){{const std::lock_guard lock(mutex);stopping=true;}wake.notify_all();if(started)pthread_join(thread,nullptr);}
};
#include "d3d12_bind_plan.inc"
namespace {
using Kind=D3D12State::Kind;
constexpr std::uint32_t resource_flag_use_tight_alignment=0x400;
constexpr std::uint32_t ok=0,false_ok=1,not_implemented=0x80004001U,no_interface=0x80004002U,pointer_error=0x80004003U,fail=0x80004005U,
    invalid=0x80070057U,no_memory=0x8007000eU,unsupported=0x887a0004U,not_found=0x887a0002U;
constexpr std::uint64_t descriptor_size=X64ARM_D3D12_DESCRIPTOR_STRIDE;
constexpr std::uint64_t descriptor_arena_handle=X64ARM_D3D12_DESCRIPTOR_ARENA_HANDLE;
constexpr std::uint64_t descriptor_arena_handles=X64ARM_D3D12_DESCRIPTOR_ARENA_HANDLES;
constexpr std::size_t descriptor_arena_bytes=descriptor_arena_handles>>X64ARM_D3D12_DESCRIPTOR_WORD_SHIFT;
static_assert((descriptor_size>>X64ARM_D3D12_DESCRIPTOR_WORD_SHIFT)==sizeof(std::uint64_t));
constexpr std::uint64_t descriptor_empty=1,descriptor_constant=UINT64_C(1)<<63;
using Descriptor=D3D12State::Descriptor;
// CBV／空描述元的數值槽映射：2026-11-08《暗影》中畫質 720p 2 vCPU 與常駐入口同開，各兩輪 47.35 → 49.25 FPS、
// 低於 30 FPS 的秒數 29 → 10，畫面核對一致，改為預設開啟。X64ARM_D3D12_DESCRIPTOR_WORDS=0 關閉。
// 重播命令清單時，單一命令因參數不合法或後端不支援而失敗：只略過那一個命令，清單其餘部分照常執行（整份略過會讓後面的繪製與
// 資源轉換全部消失）。每種命令第一次略過時列出原因；宿主端資源不足等其他例外不在此列。X64ARM_D3D12_STRICT_COMMANDS=1 回到整份略過（診斷用）。
bool d3d12_skip_command(std::string_view op,const char* reason){
    static const bool strict=[] {const auto* value=std::getenv("X64ARM_D3D12_STRICT_COMMANDS");return value && std::string_view(value)=="1";}();
    if(strict)return false;
    static std::mutex mutex;static std::set<std::string,std::less<>> seen;const std::lock_guard lock(mutex);
    if(seen.emplace(op).second)std::fprintf(stderr,"[d3d12] 略過失敗的命令 %.*s：%s\n",static_cast<int>(op.size()),op.data(),reason);
    return true;
}
bool d3d12_descriptor_words() noexcept {
    static const bool enabled=[] {
        const auto* value=std::getenv("X64ARM_D3D12_DESCRIPTOR_WORDS");
        return !value || std::string_view(value)!="0";
    }();
    return enabled;
}
std::uint64_t d3d12_constant_word(std::uint64_t address,std::uint32_t size) noexcept {
    if((address&(descriptor_constant|255U)) || !size || size>65536U || (size&255U))return 0;
    return descriptor_constant|address|((size>>8)-1);
}
Descriptor d3d12_decode_word(std::uint64_t word) noexcept {
    if(word==descriptor_empty)return {};
    return {Descriptor::Type::Constant,static_cast<std::uint32_t>(((word&255U)+1)<<8),0,word&~(descriptor_constant|255U),{}};
}
std::uint64_t d3d12_load_word(D3D12State::Heap& heap,std::uint64_t index) noexcept {
    if(heap.descriptor_words.empty())return 0;
    return std::atomic_ref(heap.descriptor_words[index]).load(std::memory_order_acquire);
}
// 只有呼叫端已取得分段鎖或正處於排除 worker 寫入的重播範圍時，才能借用完整描述元。
const Descriptor& d3d12_descriptor_value(D3D12State::Heap& heap,std::uint64_t index,Descriptor& decoded) noexcept {
    if(const auto word=d3d12_load_word(heap,index))return decoded=d3d12_decode_word(word);
    return heap.descriptors[index];
}
bool d3d12_descriptor_source_cache() noexcept {
    static const bool enabled=[] {
        const auto* value=std::getenv("X64ARM_D3D12_DESCRIPTOR_SOURCE_CACHE");
        return value && std::string_view(value)=="1";
    }();
    return enabled;
}
constexpr unsigned descriptor_page_shift=16;
constexpr std::uint64_t descriptor_page_mask=(UINT64_C(1)<<descriptor_page_shift)-1;
// 描述元控制代碼：CPU／GPU 位址皆為堆積基底加索引×32。
// 依位址索引找出 handle 所屬堆積與項目索引（每次重播會為每個表項目查詢，不能逐一掃描所有堆積）。
// 沿用原有索引鎖契約。每個 64 KiB 範圍最多屬於一個堆積，執行緒私有快取不需在 worker 間共享。
std::pair<D3D12State::Heap*,std::uint64_t> d3d12_heap_at(D3D12State& bridge,std::uint64_t handle,bool gpu){
    static const bool enabled=[] {
        const auto* value=std::getenv("X64ARM_D3D12_DESCRIPTOR_PAGE_CACHE");
        return !value || std::string_view(value)!="0";
    }();
    struct Hit {std::uint64_t epoch{},page{},base{};D3D12State::Heap* heap{};};
    thread_local std::array<Hit,64> hits{};
    const auto page=handle>>descriptor_page_shift;
    auto* entry=enabled?&hits[page&(hits.size()-1)]:nullptr;
    D3D12State::Heap* heap=nullptr;
    std::uint64_t base{};
    const bool hit=entry && entry->epoch==bridge.descriptor_epoch && entry->page==page;
    if(hit){
        heap=entry->heap;base=entry->base;
    }else{
        auto it=bridge.descriptor_ranges.upper_bound(handle);
        if(it==bridge.descriptor_ranges.begin())return {};
        --it;
        heap=it->second;base=it->first;
    }
    const auto offset=handle-base;
    if(base!=(gpu?heap->gpu:heap->cpu) || offset>=std::uint64_t{heap->count}*descriptor_size || offset%descriptor_size)return {};
    if(entry && !hit)*entry=Hit{bridge.descriptor_epoch,page,base,heap};
    return {heap,offset/descriptor_size};
}
// 診斷（X64ARM_TRACE_D3D12_TABLE_SPACE）：每個描述元槽位最後一次鏡像更新看到的內容（0x80＝更新過、0x10＝解析到資源、低 3 位＝描述元型別）。
static std::vector<std::uint64_t>& d3d12_mirror_written(const void* mirror,std::size_t count){
    static std::mutex lock;static std::map<const void*,std::vector<std::uint64_t>> table;const std::lock_guard guard(lock);
    auto& history=table[mirror];if(history.size()<count)history.resize(count,0);return history;
}
static bool d3d12_mirror_history_enabled(){static const bool value=std::getenv("X64ARM_TRACE_D3D12_TABLE_SPACE")!=nullptr;return value;}
static std::vector<std::uint8_t>& d3d12_mirror_history(const void* heap,std::size_t count){
    static std::mutex lock;static std::map<const void*,std::vector<std::uint8_t>> table;const std::lock_guard guard(lock);
    auto& history=table[heap];if(history.size()<count)history.resize(count,0);return history;
}
bool d3d12_same_descriptor(const Descriptor& left,const Descriptor& right) noexcept {
    switch(right.type){
        case Descriptor::Type::Empty:return true;
        case Descriptor::Type::Constant:return left.address==right.address && left.size==right.size;
        case Descriptor::Type::Sampler:return right.data && right.data->sampler && left.data && left.data->sampler==right.data->sampler;
        case Descriptor::Type::Shader:case Descriptor::Type::Unordered:
            return right.data && left.data==right.data && left.resource==right.resource;
        default:return false;
    }
}
// CBV／空槽之間的更新不改變 SRV／UAV 鏡像。CBV 綁定直接讀槽值。
// 原槽若是完整描述元，交由分段鎖下的所有權轉換，並維持既有的待更新標記。
bool d3d12_try_write_word(D3D12State::Heap& heap,std::uint64_t index,std::uint64_t word,
                          bool skip_same,D3D12Submitter* stats) noexcept {
    if(!word || heap.descriptor_words.empty())return false;
    std::atomic_ref slot(heap.descriptor_words[index]);
    auto previous=slot.load(std::memory_order_acquire);
    if(!previous)return false;
    const bool same=skip_same && previous==word;
    if(!same && !slot.compare_exchange_strong(previous,word,std::memory_order_release,std::memory_order_relaxed))
        return false;
    if(stats && ((previous^word)&descriptor_constant)==0)
        (same?stats->stats.copy_skipped:stats->stats.copy_written).fetch_add(1,std::memory_order_relaxed);
    // CBV 鏡像開啟後，數值槽（CBV／空描述元）的改變也要更新鏡像；旗標讀取與開啟端的整堆標記以 seq_cst 排序。
    if(!same && std::atomic_ref<bool>(heap.constant_mirror).load(std::memory_order_seq_cst))D3D12State::mark_dirty(heap,index);
    return true;
}
bool d3d12_store_descriptor(D3D12State& bridge,D3D12State::Heap& heap,std::uint64_t index,Descriptor& value,
                            std::uint64_t word,bool skip_same=false,D3D12Submitter* stats=nullptr) {
    Descriptor previous;
    {
        const std::lock_guard lock(bridge.descriptor_lock(&heap,index));
        auto& owned=heap.descriptors[index];
        Descriptor decoded;
        const auto& current=d3d12_descriptor_value(heap,index,decoded);
        if(skip_same && current.type==value.type){
            const bool same=d3d12_same_descriptor(current,value);
            if(stats)(same?stats->stats.copy_skipped:stats->stats.copy_written).fetch_add(1,std::memory_order_relaxed);
            if(same)return false;
        }
        // 轉換所有權時先交換完整槽，再發布數值。讀到零的讀者會取同一把鎖。
        if(word && !heap.descriptor_words.empty())std::swap(owned,previous);
        else std::swap(owned,value);
        D3D12State::descriptor_written(heap,index);
        if(!heap.descriptor_words.empty())
            std::atomic_ref(heap.descriptor_words[index]).store(word,std::memory_order_release);
    }
    return true;
}
// 完整描述元先在本地建好。取消或發生例外時保留原項目，舊參照在鎖外釋放。
struct D3D12DescriptorWrite {
    D3D12State& state;D3D12State::Heap* heap{};std::uint64_t index{};D3D12State::Descriptor value;bool active{};
    const int exceptions=std::uncaught_exceptions();
    D3D12DescriptorWrite(D3D12State& owner,D3D12State::Heap* target,std::uint64_t slot):state(owner),heap(target),index(slot),active(target!=nullptr){}
    explicit operator bool() const noexcept {return heap!=nullptr;}
    void cancel() noexcept {active=false;}
    D3D12DescriptorWrite(const D3D12DescriptorWrite&)=delete;D3D12DescriptorWrite& operator=(const D3D12DescriptorWrite&)=delete;
    ~D3D12DescriptorWrite(){
        if(!active || std::uncaught_exceptions()!=exceptions)return;
        const auto word=value.type==Descriptor::Type::Empty?descriptor_empty:0;
        if(d3d12_try_write_word(*heap,index,word,false,nullptr))return;
        d3d12_store_descriptor(state,*heap,index,value,word);
        D3D12State::mark_dirty(*heap,index);
    }
};

D3D12State::Descriptor d3d12_read_descriptor(D3D12State& bridge,D3D12State::Heap& heap,std::uint64_t index,bool copying=false){
    if(const auto word=d3d12_load_word(heap,index))return d3d12_decode_word(word);
    if(heap.source_generations.empty()){
        const std::lock_guard lock(bridge.descriptor_lock(&heap,index));
        Descriptor decoded;
        return d3d12_descriptor_value(heap,index,decoded);
    }
    // 版本未改變時以快照取值，免讓同讀者彼此排隊。弱參照避免快取延長已釋放 heap 或資源的生命期。
    // 持有映射讀鎖的 worker 與協調者共用此路徑，epoch 隔離物件表世代及裝置重建。
    struct Hit {
        std::uint64_t epoch{},handle{},generation{};
        D3D12State::Descriptor value;
        std::weak_ptr<const D3D12State::DescriptorData> data,copy_reference;
        unsigned repeated_copies{};
        bool has_data{};
    };
    static const bool copy_references=[] {
        const auto* value=std::getenv("X64ARM_D3D12_DESCRIPTOR_REFERENCE_CACHE");
        return value && std::string_view(value)=="1";
    }();
    thread_local std::array<Hit,128> hits{};
    const auto handle=heap.cpu+index*descriptor_size;
    const auto slot=handle/descriptor_size;
    auto& hit=hits[(slot^(slot>>11))&(hits.size()-1)];
    const std::atomic_ref generation(heap.source_generations[index]);
    if(hit.epoch==bridge.descriptor_epoch && hit.handle==handle && hit.generation==generation.load(std::memory_order_acquire)){
        auto value=hit.value;
        if(!hit.has_data)return value;
        const bool reuse=copying && copy_references;
        if(reuse && (value.data=hit.copy_reference.lock()))return value;
        if((value.data=hit.data.lock())){
            // 熱來源保留同一份 view 與鏡像快取。各 worker 的複製改用自己的控制區塊，減少共用參照計數爭用。
            // 執行緒區域快取只存弱參照。新控制區塊直接持原始資料，跨堆積複製也不串接所有權鏈。
            if(reuse && hit.repeated_copies<2 && ++hit.repeated_copies==2){
                if(auto original=value.data->weak_from_this().lock()){
                    try{
                        auto owner=std::make_shared<decltype(original)>(std::move(original));
                        value.data={std::move(owner),value.data.get()};
                        hit.copy_reference=value.data;
                    }catch(const std::bad_alloc&){}
                }
            }
            return value;
        }
    }
    D3D12State::Descriptor value;std::uint64_t version{};
    {const std::lock_guard lock(bridge.descriptor_lock(&heap,index));
        Descriptor decoded;
        value=d3d12_descriptor_value(heap,index,decoded);version=generation.load(std::memory_order_relaxed);}
    hit={bridge.descriptor_epoch,handle,version,{value.type,value.size,value.resource,value.address,{}},value.data,{},0,bool(value.data)};
    return value;
}

// 描述元複製到著色器可見堆積：翻譯結果已發布時，複製端直接寫入鏡像，與實體驅動把描述元寫進堆積記憶體相同，
// 重播與編碼執行緒不必逐項處理（每幀整批複製數萬個描述元的程式，重播端原本約一半時間花在這裡）。
// D3D12 規定 GPU 使用中的槽位不得改寫，所以寫入時不會有在途命令讀取它。X64ARM_D3D12_MIRROR_DIRECT=0 關閉。
bool d3d12_mirror_direct() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D12_MIRROR_DIRECT");return !value || std::string_view(value)!="0";}();
    return enabled;
}
struct D3D12MirrorValue {std::uint64_t texture{},meta{},address{},length{};bool valid{};};
// 在描述元存入目的槽之前取值：之後槽位可能被其他執行緒改寫，不再借用來源的共用資料。
D3D12MirrorValue d3d12_mirror_value(const D3D12State::Heap& heap,const D3D12State::Descriptor& value) noexcept {
    if(!heap.direct || (value.type!=Descriptor::Type::Shader && value.type!=Descriptor::Type::Unordered))return {};
    if(!value.resource){const auto empty=heap.direct->empty.load(std::memory_order_acquire);return {empty,0,0,0,empty!=0};}
    const auto* const cache=value.data && value.data->mirror?&*value.data->mirror:nullptr;
    if(!cache || !cache->published.load(std::memory_order_acquire) || !cache->alive->load(std::memory_order_acquire))return {};
    return {cache->texture,cache->texture_meta,cache->buffer[0],cache->buffer[1]&UINT32_MAX,true};
}
// 描述元已存入槽位之後呼叫。旗標的讀取與開啟端「先設旗標、再把整個堆積標為待更新」以 seq_cst 排序：
// 這裡讀到尚未開啟，開啟端之後一定會重新讀到這個槽位的新描述元。傳回假時由呼叫端標記待更新。
bool d3d12_write_mirror(D3D12State::Heap& heap,std::uint64_t index,const D3D12MirrorValue& value) noexcept {
    auto& direct=*heap.direct;
    auto* const textures=direct.textures.load(std::memory_order_acquire);auto* const buffers=direct.buffers.load(std::memory_order_acquire);
    if(!textures || !buffers || std::atomic_ref<std::uint8_t>(heap.dirty[index]).load(std::memory_order_seq_cst) ||
       std::atomic_ref<bool>(heap.counter_mirror).load(std::memory_order_seq_cst))return false;
    std::uint8_t* typed=nullptr;
    if(std::atomic_ref<bool>(heap.typed_mirror).load(std::memory_order_seq_cst) && !(typed=direct.typed.load(std::memory_order_acquire)))return false;
    std::atomic_ref word(heap.mirrored[index>>6]);const auto bit=std::uint64_t{1}<<(index&63U);
    if(!(word.load(std::memory_order_relaxed)&bit))word.fetch_or(bit,std::memory_order_relaxed);
    std::memcpy(textures+index*8,&value.texture,8);
    const std::uint64_t buffer[2]{value.address,value.length};std::memcpy(buffers+index*16,buffer,16);
    if(typed){const std::uint64_t entry[2]{value.texture,value.meta};std::memcpy(typed+index*16,entry,16);}
    return true;
}

enum class DescriptorTransfer {None,Constant,Simple,Ranges};
DescriptorTransfer d3d12_descriptor_transfer(std::string_view member) noexcept {
    if(member=="CreateConstantBufferView")return DescriptorTransfer::Constant;
    if(member=="CopyDescriptorsSimple")return DescriptorTransfer::Simple;
    if(member=="CopyDescriptors")return DescriptorTransfer::Ranges;
    return DescriptorTransfer::None;
}
using DescriptorArguments=std::array<std::uint64_t,6>; // 不含 This 與堆積種類。
DescriptorArguments d3d12_descriptor_arguments(const WindowsCall& call,DescriptorTransfer transfer){
    DescriptorArguments arguments{};
    const unsigned count=transfer==DescriptorTransfer::Ranges?6U:transfer==DescriptorTransfer::Simple?3U:2U;
    for(unsigned i=0;i<count;++i)arguments[i]=call(i+1);
    return arguments;
}
// CopyDescriptors 在映射固定期間同步走訪四個客體陣列。僅借用當次呼叫中
// 同一可讀頁能覆蓋的陣列，仍在原來的次序取值。跨頁、外部 backing 等情況
// 交給逐項載入，避免預讀後段影響例外發生前已複製的目的槽。
template<class T> struct DescriptorArray {
    GuestMemory& memory;
    const std::uint64_t address;
    const std::uint8_t* data{};
    DescriptorArray(GuestMemory& mem,std::uint64_t base,std::uint32_t count,bool mapped)
        :memory(mem),address(base){
        if(mapped && base && count>1){
            const auto view=memory.native_window(GuestAddress{base},1U);
            if(view.after>=sizeof(T)*count)data=view.data;
        }
    }
    T operator[](std::uint32_t i)const{
        const auto offset=sizeof(T)*i;
        if(!data)return static_cast<T>(memory.load(GuestAddress{address+offset},sizeof(T)*8));
        T value;
        std::memcpy(&value,data+offset,sizeof(value));
        return value;
    }
};
void d3d12_transfer_descriptors(D3D12State& bridge,D3D12Submitter* submitter,GuestMemory& memory,
                                const DescriptorArguments& arguments,DescriptorTransfer transfer){
    const auto arg=[&](unsigned i){return arguments[i-1];};
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    if(transfer==DescriptorTransfer::Constant){
        const auto [heap,index]=d3d12_heap_at(bridge,arg(2),false);
        if(!heap || !arg(1))return;
        std::array<std::uint8_t,12> data;
        memory.read(GuestAddress{arg(1)},data);
        Descriptor value{Descriptor::Type::Constant,0,0,0,{}};
        std::memcpy(&value.address,data.data(),8);
        std::memcpy(&value.size,data.data()+8,4);
        const auto word=d3d12_constant_word(value.address,value.size);
        if(d3d12_try_write_word(*heap,index,word,false,nullptr))return;
        d3d12_store_descriptor(bridge,*heap,index,value,word);
        D3D12State::mark_dirty(*heap,index);
        return;
    }
    // 描述元複製：參數只讀一次；每個範圍只解析一次所屬堆積，之後以索引遞增（同一範圍的描述元必在同一堆積）。
    // 超出堆積的項目與原本逐項查找相同：目的略過、來源視為空描述元。
    // 單項複製回傳是否需要重建鏡像。完整描述元在目的鎖內比對身分與交換，舊值在鎖外釋放。
    // 目的已是同一份描述元（SRV／UAV 同一次建立的鏡像快取、CBV 位址與大小、同一取樣器、皆為空）就不交換（X64ARM_D3D12_COPY_SKIP=0
    // 關閉）。電馭判客寫入描述元環時相同項只約 2%，比對放在目的鎖內，不另取鎖。
    static const bool skip_same=[] {const auto* text=std::getenv("X64ARM_D3D12_COPY_SKIP");return !text || std::string_view(text)!="0";}();
    auto* const stats=D3D12Submitter::tracing()?submitter:nullptr;
    const auto copy_entry=[&](D3D12State::Heap* source_heap,std::uint64_t source_index,D3D12State::Heap* dest_heap,std::uint64_t dest_index,bool clear_missing)->bool{
        const bool source_valid=source_heap && source_index<source_heap->count;
        if(!dest_heap || dest_index>=dest_heap->count || (!source_valid && !clear_missing))return false;
        auto word=source_valid?d3d12_load_word(*source_heap,source_index):descriptor_empty;
        if(d3d12_try_write_word(*dest_heap,dest_index,word,skip_same,skip_same?stats:nullptr))return false;
        auto incoming=word?d3d12_decode_word(word):d3d12_read_descriptor(bridge,*source_heap,source_index,true);
        if(static const char* const format_text=std::getenv("X64ARM_TRACE_D3D12_COPY_FORMAT");format_text && incoming.data &&
           incoming.data->view.format==std::strtoull(format_text,nullptr,10))
            std::fprintf(stderr,"d3d12_copy source=%llx destination=%llx source_index=%llu destination_index=%llu type=%u resource=%llx view_format=%u\n",
                static_cast<unsigned long long>(source_heap->cpu+source_index*descriptor_size),static_cast<unsigned long long>(dest_heap->cpu+dest_index*descriptor_size),
                static_cast<unsigned long long>(source_index),static_cast<unsigned long long>(dest_index),static_cast<unsigned>(incoming.type),
                static_cast<unsigned long long>(incoming.resource),incoming.data->view.format);
        if(!word && !dest_heap->descriptor_words.empty()){
            if(incoming.type==Descriptor::Type::Empty)word=descriptor_empty;
            else if(incoming.type==Descriptor::Type::Constant)word=d3d12_constant_word(incoming.address,incoming.size);
        }
        const auto mirror=word?D3D12MirrorValue{}:d3d12_mirror_value(*dest_heap,incoming);
        if(!d3d12_store_descriptor(bridge,*dest_heap,dest_index,incoming,word,skip_same,stats))return false;
        if(!mirror.valid || !d3d12_write_mirror(*dest_heap,dest_index,mirror))return true;
        if(stats)stats->stats.mirror_direct.fetch_add(1,std::memory_order_relaxed);
        return false;
    };
    const auto contiguous=[&](D3D12State::Heap* src,std::uint64_t from,D3D12State::Heap* dst,std::uint64_t to,
                              std::uint64_t count,bool clear_missing){
        if(!count || !dst || to>=dst->count)return;
        if(count==1){
            if(copy_entry(src,from,dst,to,clear_missing))D3D12State::mark_dirty(*dst,to);
            return;
        }
        const auto limit=std::min<std::uint64_t>(count,dst->count-to);
        D3D12State::DirtyRun dirty(dst);
        for(std::uint64_t j=0;j<limit;++j)if(copy_entry(src,from+j,dst,to+j,clear_missing))dirty.add(to+j);
    };
    if(transfer==DescriptorTransfer::Simple){
        const auto [dst,to]=d3d12_heap_at(bridge,arg(2),false);
        const auto [src,from]=d3d12_heap_at(bridge,arg(3),false);
        contiguous(src,from,dst,to,u32(1),false);
        return;
    }
    // 來源與目的範圍不重疊。兩組範圍同步走訪，來源不足時保留其餘目的槽。
    const auto dest_ranges=u32(1),source_ranges=u32(4);
    static const bool mapped=[]{
        const auto* value=std::getenv("X64ARM_D3D12_DESCRIPTOR_ARRAYS");
        return !value || std::string_view(value)!="0";
    }();
    // 兩側都只有一段時，不必建立四份陣列視窗和兩個範圍游標。
    // 仍按來源長度、來源控制代碼、目的長度、目的控制代碼的次序讀取。
    if(mapped && source_ranges==1 && dest_ranges==1){
        const auto available=arg(6)?memory.load(GuestAddress{arg(6)},32):1;
        const auto [src,from]=d3d12_heap_at(bridge,memory.load(GuestAddress{arg(5)},64),false);
        const auto wanted=arg(3)?memory.load(GuestAddress{arg(3)},32):1;
        const auto [dst,to]=d3d12_heap_at(bridge,memory.load(GuestAddress{arg(2)},64),false);
        contiguous(src,from,dst,to,std::min(available,wanted),true);
        return;
    }
    const DescriptorArray<std::uint64_t> dest_starts(memory,arg(2),dest_ranges,mapped),source_starts(memory,arg(5),source_ranges,mapped);
    const DescriptorArray<std::uint32_t> dest_sizes(memory,arg(3),dest_ranges,mapped),source_sizes(memory,arg(6),source_ranges,mapped);
    const auto source_size=[&](std::uint32_t range){return source_sizes.address?source_sizes[range]:1U;};
    // 一批來源常分散在同一 CPU 堆積。只重用已驗證的堆積，仍逐筆核對對齊與範圍。
    const auto locate=[&](std::uint64_t handle,D3D12State::Heap* previous){
        if(mapped && previous){
            const auto offset=handle-previous->cpu;
            if(offset<std::uint64_t{previous->count}*descriptor_size && offset%descriptor_size==0)
                return std::pair{previous,offset/descriptor_size};
        }
        return d3d12_heap_at(bridge,handle,false);
    };
    std::uint32_t source_range=0;
    std::uint64_t source_index=0,source_count=source_ranges?source_size(0):0;
    auto source=source_ranges?d3d12_heap_at(bridge,source_starts[0],false):std::pair<D3D12State::Heap*,std::uint64_t>{};
    D3D12State::Heap* previous_dest=nullptr;
    for(std::uint32_t i=0;i<dest_ranges;++i){
        const auto count=dest_sizes.address?dest_sizes[i]:1U;
        const auto [dest_heap,dest_first]=locate(dest_starts[i],previous_dest);
        previous_dest=dest_heap;
        D3D12State::DirtyRun dirty(dest_heap);
        for(std::uint64_t j=0;j<count;++j){
            while(source_range<source_ranges && source_index>=source_count){
                if(++source_range<source_ranges){
                    source_index=0;
                    source_count=source_size(source_range);
                    source=locate(source_starts[source_range],source.first);
                }
            }
            if(source_range>=source_ranges)break;
            if(copy_entry(source.first,source.second+source_index,dest_heap,dest_first+j,true))dirty.add(dest_first+j);
            ++source_index;
        }
        if(source_range>=source_ranges)return;
    }
}
// 管線庫序列化格式：識別字串＋格式版本＋名稱數，之後每筆為 UTF-16 長度與內容。識別不符即視為其他驅動版本產生。
constexpr std::array<std::uint8_t,16> library_magic{'X','6','4','A','R','M','-','P','S','O','L','I','B',0,0,1};
constexpr std::uint32_t driver_version_mismatch=0x887e0002U;
struct KindInfo {Kind kind;std::string_view prefix;std::string_view top;std::vector<std::string_view> chain;};
const std::vector<KindInfo>& kinds(){
    static const std::vector<KindInfo> list{
        {Kind::Device,"Device.","ID3D12Device14",{"ID3D12Object","ID3D12Device","ID3D12Device1","ID3D12Device2","ID3D12Device3","ID3D12Device4","ID3D12Device5","ID3D12Device6","ID3D12Device7","ID3D12Device8","ID3D12Device9","ID3D12Device10","ID3D12Device11","ID3D12Device12","ID3D12Device13","ID3D12Device14"}},
        {Kind::Queue,"Queue.","ID3D12CommandQueue",{"ID3D12Object","ID3D12DeviceChild","ID3D12Pageable","ID3D12CommandQueue"}},
        {Kind::Allocator,"Allocator.","ID3D12CommandAllocator",{"ID3D12Object","ID3D12DeviceChild","ID3D12Pageable","ID3D12CommandAllocator"}},
        {Kind::List,"List.","ID3D12GraphicsCommandList10",{"ID3D12Object","ID3D12DeviceChild","ID3D12CommandList","ID3D12GraphicsCommandList","ID3D12GraphicsCommandList1","ID3D12GraphicsCommandList2","ID3D12GraphicsCommandList3","ID3D12GraphicsCommandList4","ID3D12GraphicsCommandList5","ID3D12GraphicsCommandList6","ID3D12GraphicsCommandList7","ID3D12GraphicsCommandList8","ID3D12GraphicsCommandList9","ID3D12GraphicsCommandList10"}},
        {Kind::Fence,"Fence.","ID3D12Fence1",{"ID3D12Object","ID3D12DeviceChild","ID3D12Pageable","ID3D12Fence","ID3D12Fence1"}},
        {Kind::Resource,"Resource.","ID3D12Resource2",{"ID3D12Object","ID3D12DeviceChild","ID3D12Pageable","ID3D12Resource","ID3D12Resource1","ID3D12Resource2"}},
        {Kind::DescriptorHeap,"DescriptorHeap.","ID3D12DescriptorHeap",{"ID3D12Object","ID3D12DeviceChild","ID3D12Pageable","ID3D12DescriptorHeap"}},
        {Kind::RootSignature,"RootSignature.","ID3D12RootSignature",{"ID3D12Object","ID3D12DeviceChild","ID3D12RootSignature"}},
        {Kind::Pipeline,"Pipeline.","ID3D12PipelineState",{"ID3D12Object","ID3D12DeviceChild","ID3D12Pageable","ID3D12PipelineState"}},
        {Kind::CommandSignature,"CommandSignature.","ID3D12CommandSignature",{"ID3D12Object","ID3D12DeviceChild","ID3D12Pageable","ID3D12CommandSignature"}},
        {Kind::QueryHeap,"QueryHeap.","ID3D12QueryHeap",{"ID3D12Object","ID3D12DeviceChild","ID3D12Pageable","ID3D12QueryHeap"}},
        {Kind::Heap,"Heap.","ID3D12Heap1",{"ID3D12Object","ID3D12DeviceChild","ID3D12Pageable","ID3D12Heap","ID3D12Heap1"}},
        {Kind::PipelineLibrary,"PipelineLibrary.","ID3D12PipelineLibrary1",{"ID3D12Object","ID3D12DeviceChild","ID3D12PipelineLibrary","ID3D12PipelineLibrary1"}},
    };
    return list;
}
const KindInfo* info_of(Kind kind){for(const auto& item:kinds())if(item.kind==kind)return &item;return nullptr;}
// IDXGISwapChain4 完整 vtable 順序與 Win32 參數數量（不含 This）。
constexpr std::pair<std::string_view,unsigned> swap_methods[]{
    {"QueryInterface",2},{"AddRef",0},{"Release",0},{"SetPrivateData",3},{"SetPrivateDataInterface",2},{"GetPrivateData",3},{"GetParent",2},{"GetDevice",2},
    {"Present",2},{"GetBuffer",3},{"SetFullscreenState",2},{"GetFullscreenState",2},{"GetDesc",1},{"ResizeBuffers",5},{"ResizeTarget",1},{"GetContainingOutput",1},
    {"GetFrameStatistics",1},{"GetLastPresentCount",1},{"GetDesc1",1},{"GetFullscreenDesc",1},{"GetHwnd",1},{"GetCoreWindow",2},{"Present1",3},{"IsTemporaryMonoSupported",0},
    {"GetRestrictToOutput",1},{"SetBackgroundColor",1},{"GetBackgroundColor",1},{"SetRotation",1},{"GetRotation",1},{"SetSourceSize",2},{"GetSourceSize",2},
    {"SetMaximumFrameLatency",1},{"GetMaximumFrameLatency",1},{"GetFrameLatencyWaitableObject",0},{"SetMatrixTransform",1},{"GetMatrixTransform",1},
    {"GetCurrentBackBufferIndex",0},{"CheckColorSpaceSupport",2},{"SetColorSpace1",1},{"ResizeBuffers1",7},{"SetHDRMetaData",3},
};
// IDXGIObject、IDXGIDeviceSubObject、IDXGISwapChain–IDXGISwapChain4。
constexpr std::array<std::array<std::uint8_t,16>,7> swap_iids{{
    {0xb8,0x2f,0xc2,0xae,0xf3,0x76,0x39,0x46,0x9b,0xe0,0x28,0xeb,0x43,0xa6,0x7a,0x2e},{0x79,0x03,0x3e,0x3d,0xde,0xf9,0x58,0x4d,0xbb,0x6c,0x18,0xd6,0x29,0x92,0xf1,0xa6},
    {0xa0,0x36,0x0d,0x31,0xe7,0xd2,0x0a,0x4c,0xaa,0x04,0x6a,0x9d,0x23,0xb8,0x88,0x6a},{0xf7,0x45,0x0a,0x79,0x42,0x0d,0x76,0x48,0x98,0x3a,0x0a,0x55,0xcf,0xe6,0xf4,0xaa},
    {0xc4,0x2a,0xbe,0xa8,0x9f,0x19,0x46,0x49,0xb3,0x31,0x79,0x59,0x9f,0xb9,0x8d,0xe7},{0xdb,0x9b,0xd9,0x94,0xf8,0xf1,0xb0,0x4a,0xb2,0x36,0x7d,0xa0,0x17,0x0e,0xda,0xb1},
    {0x5a,0x5d,0x58,0x3d,0x4a,0xbd,0x9e,0x48,0xb1,0xf4,0x3d,0xbc,0xb6,0x45,0x2f,0xfb}}}; // IDXGISwapChain4 {3D585D5A-BD4A-489E-B1F4-3DBCB6452FFB}
constexpr std::array<std::uint8_t,16> iid_unknown{0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
constexpr std::array<std::uint8_t,16> iid_blob{0x08,0xfb,0xa5,0x8b,0x95,0x51,0xe2,0x40,0xac,0x58,0x0d,0x98,0x9c,0x3a,0x01,0x02}; // ID3D10Blob。
std::array<std::uint8_t,16> read_guid(const GuestMemory& memory,std::uint64_t at){std::array<std::uint8_t,16> value{};memory.read(GuestAddress{at},value);return value;}

#define D3D12_ROOT_NAME(method, opcode) std::string_view{#method},
constexpr std::array d3d12_root_binding_names{X64ARM_D3D12_ROOT_BINDING_METHODS(D3D12_ROOT_NAME)};
#undef D3D12_ROOT_NAME
constexpr std::array<std::string_view,2> d3d12_draw_names{"DrawInstanced","DrawIndexedInstanced"};
constexpr std::array<std::string_view,2> d3d12_input_names{"IASetVertexBuffers","IASetIndexBuffer"};
static_assert(d3d12_root_binding_names.size()==X64ARM_D3D12_DRAW_INSTANCED);
static_assert(X64ARM_D3D12_DRAW_INSTANCED+1==X64ARM_D3D12_DRAW_INDEXED_INSTANCED);
static_assert(X64ARM_D3D12_DRAW_INDEXED_INSTANCED+1==X64ARM_D3D12_IA_VERTEX_BUFFER &&
              X64ARM_D3D12_IA_VERTEX_BUFFER+1==X64ARM_D3D12_IA_INDEX_BUFFER);
// 清單狀態與派送的常駐錄製：名稱與槽碼由共用版面定義，形式決定占用槽數及參數位置。
enum class D3D12RecordForm {Value,Triple,Raster,Constants};
struct D3D12StateRecord {std::string_view name;std::uint32_t opcode;D3D12RecordForm form;};
#define D3D12_VALUE_RECORD(method, opcode) D3D12StateRecord{#method,opcode,D3D12RecordForm::Value},
#define D3D12_TRIPLE_RECORD(method, opcode) D3D12StateRecord{#method,opcode,D3D12RecordForm::Triple},
#define D3D12_CONSTANTS_RECORD(method, opcode) D3D12StateRecord{#method,opcode,D3D12RecordForm::Constants},
constexpr std::array d3d12_state_records{
    X64ARM_D3D12_VALUE_METHODS(D3D12_VALUE_RECORD)
    X64ARM_D3D12_TRIPLE_METHODS(D3D12_TRIPLE_RECORD)
    D3D12StateRecord{"RSSetViewports",X64ARM_D3D12_RS_VIEWPORT,D3D12RecordForm::Raster},
    D3D12StateRecord{"RSSetScissorRects",X64ARM_D3D12_RS_SCISSOR,D3D12RecordForm::Raster},
    X64ARM_D3D12_CONSTANTS_METHODS(D3D12_CONSTANTS_RECORD)
};
#undef D3D12_VALUE_RECORD
#undef D3D12_TRIPLE_RECORD
#undef D3D12_CONSTANTS_RECORD
constexpr std::uint32_t d3d12_state_first=X64ARM_D3D12_IA_INDEX_BUFFER+1;
static_assert([]{for(std::size_t i=0;i<d3d12_state_records.size();++i)if(d3d12_state_records[i].opcode!=d3d12_state_first+i)return false;return true;}());
// 錄製在內建參數區的內容：視埠與剪裁矩形從索引 1 開始，根常數從索引 4 開始。
constexpr std::size_t d3d12_raster_words=1,d3d12_constant_words=4;
struct D3D12RecordSlot {std::uint32_t opcode,first;std::uint64_t value;};
static_assert(sizeof(D3D12RecordSlot)==(1U<<X64ARM_D3D12_ROOT_BINDING_SHIFT));
constexpr auto root_buffer_capacity=X64ARM_D3D12_ROOT_BUFFER_CAPACITY;
constexpr auto root_buffer_bytes=X64ARM_D3D12_ROOT_BUFFER_HEADER+root_buffer_capacity*sizeof(D3D12RecordSlot);

// 進入宿主命令錄製、附加回呼或建立提交快照前，先取回同一清單的客體錄製內容。
// 合法使用下，這段期間沒有其他執行緒錄製該清單。空間確認及內容驗證都在發布前完成。
void d3d12_drain_recording(GuestMemory& memory,D3D12State::List& list){
    if(!list.root_buffer || !list.open)return;
    const GuestAddress count_address{list.root_buffer};
    const auto count=static_cast<std::size_t>(memory.load(count_address,32));
    if(!count)return;
    if(count>root_buffer_capacity)throw std::invalid_argument("D3D12 客體錄製槽數超界");
    std::array<D3D12RecordSlot,root_buffer_capacity> entries;
    memory.read(GuestAddress{list.root_buffer+X64ARM_D3D12_ROOT_BUFFER_HEADER},
                {reinterpret_cast<std::uint8_t*>(entries.data()),count*sizeof(D3D12RecordSlot)});
    const auto pending=std::span(entries).first(count);
    std::size_t command_count=0;
    // 每筆命令除首槽外的槽數。
    const auto extra_slots=[&](const D3D12RecordSlot& slot)->std::size_t{
        if(slot.opcode<d3d12_root_binding_names.size())return 0;
        if(slot.opcode<d3d12_state_first)return 1;
        const auto index=slot.opcode-d3d12_state_first;
        if(index>=d3d12_state_records.size())throw std::invalid_argument("D3D12 客體錄製的命令無效");
        const auto form=d3d12_state_records[index].form;
        if(form==D3D12RecordForm::Raster){
            if(slot.opcode==X64ARM_D3D12_RS_VIEWPORT)return 1;
            if(!slot.first || slot.first>X64ARM_D3D12_SCISSOR_LIMIT)throw std::invalid_argument("D3D12 客體錄製的剪裁矩形數量無效");
            return slot.first;
        }
        if(form!=D3D12RecordForm::Constants)return 0;
        const auto words=static_cast<std::uint32_t>(slot.value);
        if(!words || words>X64ARM_D3D12_ROOT_CONSTANTS_LIMIT)throw std::invalid_argument("D3D12 客體錄製的根常數數量無效");
        return (words+3)/4;
    };
    for(std::size_t i=0;i<count;++i,++command_count){
        const auto extra=extra_slots(pending[i]);
        if(extra>=count-i)throw std::invalid_argument("D3D12 客體錄製的命令不完整");
        i+=extra;
    }
    auto& commands=list.commands;const auto needed=commands.size()+command_count;
    if(needed>commands.capacity())commands.reserve(std::max(needed,commands.capacity()+commands.capacity()/2));
    memory.store(count_address,32,0);
    for(std::size_t i=0;i<count;++i){
        const auto& entry=pending[i];
        if(entry.opcode<d3d12_root_binding_names.size()){
            commands.push_back({d3d12_root_binding_names[entry.opcode],{entry.first,entry.value},{},{}});
            continue;
        }
        if(entry.opcode>=d3d12_state_first){
            const auto& record=d3d12_state_records[entry.opcode-d3d12_state_first];
            const auto low=static_cast<std::uint32_t>(entry.value);const auto high=entry.value>>32;
            const auto word=[](const D3D12RecordSlot& slot){return std::uint64_t{slot.opcode}|(std::uint64_t{slot.first}<<32);};
            commands.push_back({record.name,{},{},{}});auto& values=commands.back().values;
            switch(record.form){
            case D3D12RecordForm::Value:values.push_back(entry.value);break;
            case D3D12RecordForm::Triple:values.push_back(entry.first);values.push_back(low);values.push_back(high);break;
            case D3D12RecordForm::Raster:{
                // 視埠 24 位元組、剪裁矩形每個 16 位元組，都從首槽的 value 起連續存放；剪裁最後一槽只用前半。
                const bool viewport=entry.opcode==X64ARM_D3D12_RS_VIEWPORT;const auto rects=viewport?1U:entry.first;
                values.reserve(d3d12_raster_words+(viewport?3U:rects*2U));
                values.push_back(rects);values.push_back(entry.value);
                for(std::uint32_t n=1;n<=rects;++n){
                    const auto& extra=pending[++i];values.push_back(word(extra));
                    if(viewport || n<rects)values.push_back(extra.value);
                }
                break;
            }
            case D3D12RecordForm::Constants:{
                values.reserve(d3d12_constant_words+(low+1)/2);
                values.push_back(entry.first);values.push_back(low);values.push_back(0);values.push_back(high);
                for(std::uint32_t n=0;n<low;n+=2)values.push_back(n%4==0?word(pending[++i]):pending[i].value);
                break;
            }
            }
            continue;
        }
        const auto& extra=pending[++i];
        if(entry.opcode>=X64ARM_D3D12_IA_VERTEX_BUFFER){
            const auto slot=entry.opcode==X64ARM_D3D12_IA_VERTEX_BUFFER?entry.first:0;
            const auto packed=std::uint64_t{extra.opcode}|(std::uint64_t{extra.first}<<32);
            commands.push_back({d3d12_input_names[entry.opcode-X64ARM_D3D12_IA_VERTEX_BUFFER],
                                {slot,entry.value,packed},{},{}});
            continue;
        }
        commands.push_back({d3d12_draw_names[entry.opcode-X64ARM_D3D12_DRAW_INSTANCED],
                            {entry.first,static_cast<std::uint32_t>(entry.value),entry.value>>32,extra.opcode},{},{}});
        if(entry.opcode==X64ARM_D3D12_DRAW_INDEXED_INSTANCED)commands.back().values.push_back(extra.first);
    }
}

// 常駐錄製的視埠、剪裁矩形與根常數放在內建參數區，其餘使用 data。
std::span<const std::uint8_t> d3d12_raster_data(const D3D12State::Command& command) noexcept {
    if(command.data.empty() && command.values.size()>2)
        return {reinterpret_cast<const std::uint8_t*>(command.values.data()+d3d12_raster_words),(command.values.size()-d3d12_raster_words)*8};
    return command.data;
}
std::span<const std::uint8_t> d3d12_constant_data(const D3D12State::Command& command) noexcept {
    if(command.data.empty() && command.values.size()>d3d12_constant_words)
        return {reinterpret_cast<const std::uint8_t*>(command.values.data()+d3d12_constant_words),static_cast<std::size_t>(command.values[1])*4};
    return command.data;
}
// IA 命令將單一 16 位元組檢視放在內建參數區。多檢視及既有的間接命令使用 data。
std::span<const std::uint8_t> d3d12_input_views(const D3D12State::Command& command) noexcept {
    if(command.values.size()==3 && command.data.empty())
        return {reinterpret_cast<const std::uint8_t*>(command.values.data()+1),16};
    return command.data;
}
}
std::span<const WindowsServiceDescriptor> d3d12_export_service_descriptors(){
    static constexpr WindowsServiceDescriptor table[]{
        {"d3d12.dll","D3D12CreateDevice",4},{"d3d12.dll","#101",4},{"d3d12.dll","D3D12GetDebugInterface",2},{"d3d12.dll","D3D12SerializeRootSignature",4},
        {"d3d12.dll","D3D12SerializeVersionedRootSignature",3},{"d3d12.dll","D3D12CreateRootSignatureDeserializer",4},
        {"d3d12.dll","D3D12CreateVersionedRootSignatureDeserializer",4},{"d3d12.dll","D3D12EnableExperimentalFeatures",4},{"d3d12.dll","D3D12GetInterface",3},
    };
    return table;
}
std::span<const WindowsServiceDescriptor> d3d12_object_service_descriptors(){
    static const auto descriptors=[]{
        static std::vector<std::string> names;std::vector<std::pair<std::size_t,unsigned>> rows;
        for(const auto& item:kinds()){const auto* abi=d3d12abi::find_interface(item.top);for(const auto& method:abi->methods){rows.push_back({names.size(),method.arguments+1});names.push_back(std::string(item.prefix)+std::string(method.name));}}
        for(const auto& [name,count]:swap_methods){rows.push_back({names.size(),count+1});names.push_back("Swap."+std::string(name));}
        rows.push_back({names.size(),4});names.push_back("DXGI.CreateSwapChain");rows.push_back({names.size(),7});names.push_back("DXGI.CreateSwapChainForHwnd");
        for(const auto* name:{"Blob.QueryInterface","Blob.AddRef","Blob.Release","Blob.GetBufferPointer","Blob.GetBufferSize"})names.push_back(name);
        std::vector<WindowsServiceDescriptor> out;
        for(const auto& [index,count]:rows)out.push_back(WindowsServiceDescriptor{"internal-d3d12",names[index],count});
        const auto base=rows.size();
        for(unsigned i=0;i<5;++i)out.push_back(WindowsServiceDescriptor{"internal-d3d12",names[base+i],i==0?3U:1U});
        return out;
    }();
    return descriptors;
}
namespace detail {
// D3D12 交換鏈在 D3D11／DXGI 橋接層的顯示身分（windows_d3d11.cpp 的 D3D11State::display_swaps）：讀取全螢幕描述與同步緩衝描述。
bool dxgi_display_swap_fullscreen_desc(const D3D11State*,std::uint64_t swap,std::array<std::uint8_t,20>& desc) noexcept;
void dxgi_display_swap_query(const D3D11State&,GuestMemory&,std::uint64_t swap,std::uint64_t flag,std::uint64_t target);
void dxgi_display_swap_buffers(D3D11State*,std::uint64_t swap,std::uint32_t width,std::uint32_t height,std::uint32_t format,std::uint32_t count,std::uint32_t flags) noexcept;
std::shared_ptr<void> host_anonymous_pages(std::size_t size); // windows_mapping.cpp
std::shared_ptr<void> host_composed_pages(std::size_t total,std::vector<std::shared_ptr<void>> owners,
                                          std::span<const std::pair<std::size_t,std::span<std::uint8_t>>> segments,std::size_t zero_chunk=65536,
                                          std::span<std::uint8_t> zeros={}); // windows_mapping.cpp
constexpr std::size_t tile_alias_zero_default_kb=4096; // 磚別名尾段零分頁塊的預設大小（KiB），見 refresh_tile_alias：2 GiB 別名 64 KiB 時建立 10.4 秒、4 MiB 時 2.9 ms。
}
bool WindowsServices::d3d12_queue(std::uint64_t object) const{return d3d12_ && d3d12_->queues.contains(object);}
bool WindowsServices::d3d12_record(GuestMemory& memory,std::uint64_t list,D3D12Replay replay){
    if(!d3d12_)return false;const auto found=d3d12_->lists.find(list);if(found==d3d12_->lists.end() || !found->second.open)return false;
    d3d12_drain_recording(memory,found->second);
    found->second.commands.push_back({"Callback",{found->second.callbacks.size()},{},{}});found->second.callbacks.push_back(std::move(replay));return true;
}
std::uint64_t WindowsServices::d3d12_device_of(std::uint64_t object) const{
    if(!d3d12_)return 0;if(d3d12_->devices.contains(object))return object;const auto found=d3d12_->objects.find(object);return found==d3d12_->objects.end()?0:found->second.device;
}
// 遊戲銷毀升頻情境（改解析度、畫質或關閉選項）時釋放後端的升頻器與歷史紋理。
void WindowsServices::release_temporal_upscaler(std::uint64_t device,std::uint64_t history){
    if(!d3d12_)return;const auto found=d3d12_->devices.find(device);
    if(found!=d3d12_->devices.end() && found->second.native)found->second.native->graphics_temporal_upscale_release(history);
}
std::shared_ptr<NativeOpenGlContext> on12_backend(D3D12State* state,std::uint64_t device,std::uint32_t& level){
    if(!state || !state->devices.contains(device))return {};
    const auto& entry=state->devices.at(device);
    level=entry.level;
    return entry.native;
}
bool on12_direct_queue(D3D12State* state,std::uint64_t device,std::uint64_t queue){
    return state && state->queues.contains(queue) && state->queues.at(queue)==0 && state->objects.at(queue).device==device;
}
std::shared_ptr<GraphicsResource> on12_resource(D3D12State* state,std::uint64_t device,std::uint64_t resource){
    if(!state || !state->resources.contains(resource) || state->objects.at(resource).device!=device)return {};
    const auto& entry=state->resources.at(resource);
    if(entry.heap_type!=1 || (entry.reserved && entry.reserved->host_capable))return {}; // 後者的底層緩衝會隨對映更換
    return entry.gpu;
}
bool WindowsServices::d3d12_resource_width(std::uint64_t resource,std::uint64_t& width) const{
    if(!d3d12_)return false;const auto found=d3d12_->resources.find(resource);if(found==d3d12_->resources.end())return false;width=found->second.width;return true;
}
namespace {
// CPU 可見堆積（UPLOAD／READBACK／CPU 可見 CUSTOM）的零複製後備：匿名宿主分頁（初始為零、宿主分頁對齊），
// 同時映入客體位址空間並作為 Metal 緩衝內容，與 UMA 上實體 D3D12 的系統記憶體堆積相同。
// X64ARM_D3D12_ZERO_COPY=0 回到客體堆積後備加每次重播上傳／讀回。
bool d3d12_zero_copy_enabled(){static const bool value=[] {const auto* text=std::getenv("X64ARM_D3D12_ZERO_COPY");return !text || std::string_view(text)!="0";}();return value;}
std::shared_ptr<void> d3d12_host_pages(std::size_t size){return detail::host_anonymous_pages(size);}
// 診斷（X64ARM_TRACE_D3D12_MEMORY）：保留緩衝對映更新與換緩衝的型態累計，由 d3d12_trace_memory 一併輸出。
bool d3d12_memory_trace_enabled() noexcept {static const bool enabled=std::getenv("X64ARM_TRACE_D3D12_MEMORY")!=nullptr;return enabled;}
struct D3D12TileEvent {std::uint64_t count{},items{},ns{};};
std::map<std::string,D3D12TileEvent>& d3d12_tile_events(){static std::map<std::string,D3D12TileEvent> events;return events;}
std::mutex& d3d12_tile_events_lock(){static std::mutex lock;return lock;}
void d3d12_tile_event(std::string key,std::uint64_t items=0,std::uint64_t ns=0){
    if(!d3d12_memory_trace_enabled())return;
    const std::lock_guard lock(d3d12_tile_events_lock());auto& event=d3d12_tile_events()[std::move(key)];++event.count;event.items+=items;event.ns+=ns;
}
// 同一診斷的計時：範圍結束時把經過時間與項目數記到指定型態。
struct D3D12TileTimer {
    const char* key;std::uint64_t items{};std::uint64_t started{d3d12_memory_trace_enabled()?clock_gettime_nsec_np(CLOCK_UPTIME_RAW):0};
    explicit D3D12TileTimer(const char* name):key(name){}
    D3D12TileTimer(const D3D12TileTimer&)=delete;D3D12TileTimer& operator=(const D3D12TileTimer&)=delete;
    ~D3D12TileTimer(){if(started)d3d12_tile_event(key,items,clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-started);}
};
// 保留緩衝未對映磚共用的零分頁：全程序一塊，永遠不寫入。
std::span<std::uint8_t> d3d12_zero_pages(){
    constexpr std::size_t size=std::size_t{1}<<20;static const auto pages=d3d12_host_pages(size);
    return pages?std::span<std::uint8_t>(static_cast<std::uint8_t*>(pages.get()),size):std::span<std::uint8_t>{};
}
// 緩衝範圍內已對映的連續區段（位元組）；不以堆積分頁承載的資源整段都可存取。
std::vector<std::pair<std::uint64_t,std::uint64_t>> d3d12_mapped_ranges(const D3D12State::Resource& r,std::uint64_t first,std::uint64_t length){
    if(!length)return {};
    const auto end=first+length;if(!r.reserved || !r.reserved->host_pages)return {{first,end}};
    std::vector<std::pair<std::uint64_t,std::uint64_t>> ranges;const auto& tiles=r.reserved->host_tiles;
    for(auto tile=tiles.lower_bound(static_cast<std::uint32_t>(first/65536));tile!=tiles.end() && std::uint64_t{tile->first}*65536<end;++tile){
        const auto low=std::max(first,std::uint64_t{tile->first}*65536),high=std::min(end,std::uint64_t{tile->first}*65536+65536);
        if(!ranges.empty() && ranges.back().second==low)ranges.back().second=high;else ranges.emplace_back(low,high);
    }
    return ranges;
}
// 診斷沿用既有 D3D12 開關。每個物件／操作只記前四次及二的冪次，
// 最多保存 256 個計數；不因輪詢密集而持續輸出，也不讓記錄失敗影響同步契約。
// 診斷（X64ARM_TRACE_D3D12_READBACK=2）：進入 3D 場景（單幀直接繪製超過 1000）後第 200～320 幀，逐筆列出佇列提交、
// Wait／Signal、fence 完成、緩衝複製、運算派送與 UAV 計數器綁定的順序。
std::atomic<std::uint32_t>& d3d12_scene_frames() noexcept {static std::atomic<std::uint32_t> frames{};return frames;}
bool d3d12_order_trace() noexcept {
    // X64ARM_TRACE_D3D12_ORDER=1：不限幀數，全程記錄各佇列的提交、Wait 與 Signal。
    static const bool always=[] {const auto* value=std::getenv("X64ARM_TRACE_D3D12_ORDER");return value && std::string_view(value)=="1";}();
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_TRACE_D3D12_READBACK");return value && std::string_view(value)=="2";}();
    if(always)return true;if(!enabled)return false;const auto n=d3d12_scene_frames().load(std::memory_order_relaxed);return n>=200 && n<320;
}
// 診斷：X64ARM_TRACE_D3D12_PASS_STATS=<目錄> 在第 X64ARM_TRACE_D3D12_PASS_STATS_FRAME 次呈現（預設 600）之後的那一幀，
// 每段 render target（RT0 為 960×540 以上的 2D 紋理）在第一次繪製前與換目標前各讀回一次，列出相異字數、管線與著色器鍵，
// 並存 1/4 取樣的原始像素；運算派送只列著色器鍵。用來找出場景色由有內容變成單一色的那一段。
// 呈現次數無法預估時（要先操作到特定場景），建立 <目錄>/trigger 檔：下一次檢查到（每 16 次呈現）即改為傾印其後的那一幀，並刪除觸發檔。
struct D3D12PassStats {const char* dir{};std::atomic<unsigned> frame{600};std::atomic<unsigned> presents{},sequence{};};
D3D12PassStats& d3d12_pass_stats() noexcept {
    static D3D12PassStats state{std::getenv("X64ARM_TRACE_D3D12_PASS_STATS"),[] {const auto* text=std::getenv("X64ARM_TRACE_D3D12_PASS_STATS_FRAME");return text?static_cast<unsigned>(std::strtoul(text,nullptr,10)):600U;}()};
    return state;
}
bool d3d12_pass_stats_active() noexcept {
    auto& state=d3d12_pass_stats();return state.dir && *state.dir && state.presents.load(std::memory_order_relaxed)==state.frame.load(std::memory_order_relaxed);
}
// 類型化資源與原始緩衝區上的 64 位元原子（SM 6.6）。Metal Apple9 提供 RG32Uint 紋理（texture2d<ulong>）與
// atomic_ulong 的 min／max（後端 graphics_atomic64_supported）；預設回報（SILENT HILL f 的 SM6 管線需要），X64ARM_D3D12_ATOMIC64=0 關閉。
bool d3d12_atomic64_enabled() noexcept {
    static const bool enabled=[]{const char* value=std::getenv("X64ARM_D3D12_ATOMIC64");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// D3D12 平面式深度模板格式（R32G8X24_TYPELESS、D32_FLOAT_S8X24_UINT、R24G8_TYPELESS、D24_UNORM_S8_UINT）：子資源依序為
// 深度平面的全部 mip／陣列層，再接 stencil 平面；複製時深度平面每像素 4 位元組（R32_TYPELESS）、stencil 平面 1 位元組（R8_TYPELESS）。
unsigned d3d12_format_planes(std::uint32_t format) noexcept {return format==19 || format==20 || format==44 || format==45?2U:1U;}
std::uint32_t d3d12_plane_format(std::uint32_t format,unsigned plane) noexcept {return d3d12_format_planes(format)==2?(plane?60U:39U):format;}
void trace_d3d12_fence(std::string_view operation,std::uint64_t object,std::uint64_t value,
    std::uint64_t previous,std::uint64_t queue=0) noexcept {
    static const bool enabled=std::getenv("X64ARM_TRACE_D3D12")!=nullptr;
    if(!enabled)return;
    try{
        static std::mutex mutex;
        static std::map<std::pair<std::string_view,std::uint64_t>,std::uint64_t> counts;
        std::uint64_t count{};
        {const std::lock_guard lock(mutex);const auto key=std::pair{operation,object};
            auto found=counts.find(key);if(found==counts.end()){
                if(counts.size()>=256)return;found=counts.emplace(key,0).first;
            }
            count=++found->second;
        }
        if(count<=4 || (count && !(count&(count-1))))
            std::fprintf(stderr,"[d3d12_fence] op=%.*s object=%llx value=%llu previous=%llu queue=%llx sample=%llu\n",
                static_cast<int>(operation.size()),operation.data(),static_cast<unsigned long long>(object),
                static_cast<unsigned long long>(value),static_cast<unsigned long long>(previous),
                static_cast<unsigned long long>(queue),static_cast<unsigned long long>(count));
    }catch(...){}
}
// 診斷 X64ARM_TRACE_D3D12_FENCE_WAITS=<檔案>：記錄會阻塞的 SetEventOnCompletion（R 時間 fence 要求值 已完成值 已提交值 事件）、
// 觸發事件的 fence 完成（C 時間 fence 值）與 Present（P 時間），用來看幀間空檔前客體在等哪一個值。
std::FILE* d3d12_fence_wait_trace() noexcept {
    static std::FILE* const file=[]()->std::FILE* {const auto* path=std::getenv("X64ARM_TRACE_D3D12_FENCE_WAITS");return path && *path?std::fopen(path,"w"):nullptr;}();
    return file;
}
double d3d12_trace_seconds() noexcept {return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();}
// 呼叫端持圖形鎖，或在協調者的獨占映射鎖內套用完成值。已排入的 Signal／Wait 保留 fence 的共享狀態。
void d3d12_complete_fence(D3D12State::Fence& fence,RuntimeState& runtime,D3D12Submitter* submitter,std::uint64_t object,std::uint64_t value){
    trace_d3d12_fence("complete",object,value,fence.value.load(std::memory_order_acquire));
    if(d3d12_order_trace())std::fprintf(stderr,"d3d12_order fence完成 fence=%llx 值=%llu\n",static_cast<unsigned long long>(object),static_cast<unsigned long long>(value));
    std::unique_lock<std::mutex> lock;if(submitter)lock=std::unique_lock(submitter->mutex);
    fence.value.store(value,std::memory_order_release);
    std::erase_if(fence.waits,[&](const auto& item){if(item.first>value)return false;item.second->store(true,std::memory_order_release);return true;});
    if(lock.owns_lock())lock.unlock();
    if(submitter)submitter->wake.notify_one();
    if(auto* trace=d3d12_fence_wait_trace();trace && std::any_of(fence.events.begin(),fence.events.end(),[&](const auto& item){return item.first<=value;})){
        static std::mutex mutex;const std::lock_guard trace_lock(mutex);std::fprintf(trace,"C %.6f %llx %llu\n",d3d12_trace_seconds(),static_cast<unsigned long long>(object),static_cast<unsigned long long>(value));std::fflush(trace);}
    std::erase_if(fence.events,[&](const auto& item){if(item.first>value)return false;fence.delivery.deliver(runtime.wait_objects,item.second);return true;});
    std::erase_if(fence.groups,[&](const auto& item){
        auto& group=*item.second;if(!group.remaining)return true; // ANY 已由其他 fence 達成
        if(item.first>value)return false;
        if(!--group.remaining)fence.delivery.deliver(runtime.wait_objects,group.event);
        return true;});
}
}
// fence 達到 value：設定完成值並觸發已達門檻的事件。
void WindowsServices::d3d12_signal_fence(GuestMemory& memory,std::uint64_t object,std::uint64_t value){
    if(!d3d12_)return;const auto found=d3d12_->fences.find(object);if(found==d3d12_->fences.end())return;
    const auto fence=found->second;
    if(!gpu_event_undelivered(fence->delivery,fence->events,value)){d3d12_complete_fence(*fence,runtime_,d3d12_submitter_.get(),object,value);return;}
    // CPU 端連續 Signal：完成值立即可見，事件等前一次放行的等待者取走訊號後再設定。
    auto events=std::exchange(fence->events,{});d3d12_complete_fence(*fence,runtime_,d3d12_submitter_.get(),object,value);fence->events=std::move(events);
    queue_gpu_signal(memory,nullptr,object,[this,fence,object](GuestMemory&){
        d3d12_complete_fence(*fence,runtime_,d3d12_submitter_.get(),object,fence->value.load(std::memory_order_acquire));
    },false,true,[this,fence]{return gpu_event_undelivered(fence->delivery,fence->events,fence->value.load(std::memory_order_acquire));});
}
// 本地 Signal 資格核對：任何 fence 已登記、尚未觸發的完成事件中有 match 者。fence 事件表只由協調者（持獨占映射鎖時）與
// 持圖形鎖的 worker 服務修改，提交執行緒不碰；呼叫者持獨占映射鎖已排除 worker 服務。
bool d3d12_fence_events_any(const D3D12State& state,const std::function<bool(std::uint64_t)>& match){
    for(const auto& [object,fence]:state.fences){
        (void)object;if(!fence)continue;
        for(const auto& [value,event]:fence->events){(void)value;if(match(event))return true;}
        for(const auto& [value,group]:fence->groups){(void)value;if(group->remaining && match(group->event))return true;}
    }
    return false;
}
// 呼叫端持有獨占映射鎖。私有資料只由協調者存取，提交執行緒不讀寫。
bool d3d12_private_callbacks(const D3D12State& bridge,std::uint64_t self,bool release){
    const auto found=bridge.objects.find(self);
    if(found==bridge.objects.end())return false;
    if(found->second.has_interfaces())return true;
    if(!release || !found->second.device)return false;
    const auto owner=bridge.objects.find(found->second.device);
    return owner!=bridge.objects.end() && owner->second.has_interfaces();
}
// 共用 GPU 完成通知：登記後立即檢查一次（已完成者直接套用）。
// 通知佇列與套用的回呼（fence、讀回、橋接層表格）以圖形鎖保護：worker 上的 D3D11／D3D12 服務會同時存取這些狀態
// （D3D11 fence 方法也會輪詢）。持圖形鎖的 worker 必已持共用映射鎖，協調者在此等待不會與映射鎖形成循環。
void WindowsServices::queue_gpu_signal(GuestMemory& memory,std::shared_ptr<const std::atomic<bool>> done,std::uint64_t order,std::function<void(GuestMemory&)> apply,bool poll,bool state_only,std::function<bool()> defer){
    const std::lock_guard graphics_lock(graphics_mutex());
    gpu_signals_.push_back({std::move(done),order,std::move(apply),state_only,std::move(defer)});publish_gpu_signal_count();
    if(poll)poll_gpu_signals(memory);
}
// 只有當下確實有執行緒在等這個事件才延後（Windows 沒有人等待時兩次設定本來就會合併），上限 100 毫秒，避免暫停中的等待者擋住 fence。
// 等待表只有協調者能讀；D3D11 fence 方法可能在 worker 上輪詢，改以 4 毫秒為限。
bool WindowsServices::gpu_event_undelivered(const GpuEventDelivery& last,const std::vector<std::pair<std::uint64_t,std::uint64_t>>& events,std::uint64_t value) const {
    if(!last.handle || std::none_of(events.begin(),events.end(),[&](const auto& item){return item.first<=value && item.second==last.handle;}))return false;
    const auto age=std::chrono::steady_clock::now()-last.at;const bool worker=d3d12_worker_context();
    if(age>=(worker?std::chrono::milliseconds(4):std::chrono::milliseconds(100)))return false;
    const auto event=runtime_.wait_objects.find(last.handle);
    if(event==runtime_.wait_objects.end() || event->second.manual_reset || !event->second.signaled())return false;
    if(worker)return true;
    return std::any_of(threads_.items.begin(),threads_.items.end(),[&](const auto& item){const auto& thread=item.second;const auto& wait=thread.wait;
        return thread.status==ThreadStatus::Waiting && wait.kind==ThreadWaitKind::Objects && (!wait.all || wait.handles.size()==1) &&
            std::find(wait.handles.begin(),wait.handles.end(),last.handle)!=wait.handles.end();});
}
void WindowsServices::poll_gpu_signals(GuestMemory& memory,bool try_only,bool state_only){
    std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);
    if(!try_only)lock_graphics(graphics_lock);else if(!graphics_lock.try_lock())return;
    if(!state_only && kmt_shared_waits(true))kmt_wake_waiters();
    if(gpu_signals_.empty())return;
    std::set<std::uint64_t> blocked;
    for(auto it=gpu_signals_.begin();it!=gpu_signals_.end();){
        if(blocked.contains(it->order) || (state_only && !it->state_only) || (it->done && !it->done->load(std::memory_order_acquire)) || (it->defer && it->defer())){blocked.insert(it->order);++it;continue;}
        auto apply=std::move(it->apply);it=gpu_signals_.erase(it);if(apply)apply(memory);
    }
    publish_gpu_signal_count();
}
// 有待完成的 GPU 通知時沿用 X64ARM_GPU_SIGNAL_POLL_US（預設 250 µs）。非同步 Signal 尚在佇列時也要設定期限，
// 否則其他 worker 持續運算期間，停駐的等待者可能只靠自己的逾時才被喚醒。
// 診斷：X64ARM_METAL_ALTERNATE=gpu_poll:<幀數> 時同輪交替。
static bool gpu_signal_alternating() noexcept {static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_ALTERNATE");return text && std::strstr(text,"gpu_");}();return value;}
// X64ARM_GPU_SIGNAL_IDLE_POLL=0：閒置的協調者不設 GPU 通知期限，改由每個 Signal 推進共用喚醒（對照用）。
// 關閉 X64ARM_D3D12_PENDING_FENCE_POLL 時，尚在佇列中的 Signal 沒有期限，同樣維持通知。
bool WindowsServices::gpu_signal_idle_poll() noexcept {
    static const bool enabled=[] {const auto off=[](const char* name){const auto* value=std::getenv(name);return value && std::string_view(value)=="0";};
        return !off("X64ARM_GPU_SIGNAL_IDLE_POLL") && !off("X64ARM_D3D12_PENDING_FENCE_POLL");}();
    return gpu_signal_alternating()?graphics_alternate("gpu_poll",enabled):enabled;
}
std::uint64_t WindowsServices::gpu_signal_wakeup_ns() const {
    static const std::uint64_t interval=[] {const auto* value=std::getenv("X64ARM_GPU_SIGNAL_POLL_US");
        return value?std::max<std::uint64_t>(50,std::strtoull(value,nullptr,10))*1000:250000;}();
    static const bool pending_fence_poll=[] {const auto* value=std::getenv("X64ARM_D3D12_PENDING_FENCE_POLL");
        return !value || std::string_view(value)!="0";}();
    // 先讀提交工作，若讀到提交者遞減後的 0，acquire 也會看見它先前發布的 GPU 通知數。
    if(pending_fence_poll && d3d12_submitter_ && d3d12_submitter_->pending_signals.load(std::memory_order_acquire))return interval;
    return std::atomic_ref(const_cast<std::size_t&>(gpu_signal_count_)).load(std::memory_order_relaxed)?interval:0;
}
namespace {
bool d3d12_trace_latency(){static const bool value=std::getenv("X64ARM_TRACE_DXGI_LATENCY")!=nullptr;return value;}
// X64ARM_D3D12_FRAME_LATENCY_GPU=1：最大幀延遲改依 DXGI 契約限制「GPU 尚未完成」的幀數，等待物件在該幀 GPU 完成後才釋放。
// 預設關閉（待 FPS 對照）：未開啟時只限制提交執行緒尚未編碼的 Present、等待物件在排入時就釋放。
// 2026-11-20 死亡擱淺：開啟後載入崩潰仍為 2／4，不是該崩潰的修正。
bool d3d12_frame_latency_gpu(){static const bool value=[] {const auto* text=std::getenv("X64ARM_D3D12_FRAME_LATENCY_GPU");return text && std::string_view(text)=="1";}();return value;}
// 接受的最高特性等級：預設 12_1，與各項能力的回報一致。X64ARM_D3D12_FEATURE_LEVEL=<十六進位等級> 可放寬（由 cli/program_compatibility.hpp
// 對「以 12_2 建立裝置失敗就不啟動、但不使用其中未支援能力」的程式設定，也可手動指定來觀察其他程式）；只影響等級本身，
// 光線追蹤、VRS、sampler feedback 等選用能力仍照實回報。
std::uint32_t d3d12_maximum_feature_level(){
    static const std::uint32_t value=[] {
        const auto* text=std::getenv("X64ARM_D3D12_FEATURE_LEVEL");
        return std::max<std::uint32_t>(0xc100,text?static_cast<std::uint32_t>(std::strtoul(text,nullptr,16)):0U);
    }();
    return value;
}
bool d3d12_async_submit_enabled(){static const bool value=[] {const auto* text=std::getenv("X64ARM_D3D12_ASYNC_SUBMIT");return !text || std::string_view(text)!="0";}();return value;}
const WindowsServiceDescriptor d3d12_execute_method{"internal-d3d12","Queue.ExecuteCommandLists",4};
const WindowsServiceDescriptor d3d12_signal_method{"internal-d3d12","Queue.Signal",3};
const WindowsServiceDescriptor d3d12_wait_method{"internal-d3d12","Queue.Wait",3};
const WindowsServiceDescriptor d3d12_present_method{"internal-d3d12","Swap.Present",3};
const WindowsServiceDescriptor d3d12_tile_method{"internal-d3d12","Queue.ApplyTileMappings",1};
// PipelineLibrary.Load* 轉呼叫裝置建立函式期間的原始參數暫存器（RCX、RDX、R8、R9）；著色器待編譯而停駐前寫回。
std::array<std::uint64_t,4>*& d3d12_forward_registers(){thread_local std::array<std::uint64_t,4>* saved=nullptr;return saved;}
// 保留資源的磚配置：子資源依 D3D12 順序（每個陣列層的各 mip），每層的 packed mip（後端的 mip 尾段）接在該層的標準 mip 之後。
// 緩衝只有一個子資源，寬度為磚數。packed 子資源的 width 為 0、start 為 D3D12_PACKED_TILE（0xffffffff）。
struct D3D12TileLayout {
    struct Subresource {std::uint32_t width{},height{},depth{},start{};};
    std::uint32_t standard{},packed{},packed_tiles{},total{},levels{1},layers{1};
    // 非 0：單層貼圖整張落在後端的 mip 尾段，對應用程式仍回報為標準 mip（見 d3d12_tile_layout）；值為後端尾段每層的磚數。
    std::uint32_t tail_as_standard{};
    std::vector<Subresource> subresources;std::vector<std::uint32_t> packed_start;
    // 磚的位置：packed 為真時 x 是該層尾段內的磚序號（後端以 level＝標準 mip 數表示尾段）。
    struct Tile {std::uint32_t level{},layer{},x{},y{},z{};bool packed{};};
    std::uint32_t per_layer() const {return layers?total/layers:0;}
    std::optional<std::uint32_t> index(std::uint32_t subresource,std::uint32_t x,std::uint32_t y,std::uint32_t z) const {
        if(subresource>=subresources.size())return std::nullopt;
        const auto level=subresource%levels,layer=subresource/levels;
        if(level>=standard){if(y || z || x>=packed_tiles)return std::nullopt;return packed_start[layer]+x;}
        const auto& s=subresources[subresource];if(x>=s.width || y>=s.height || z>=s.depth)return std::nullopt;
        return s.start+(z*s.height+y)*s.width+x;
    }
    Tile tile(std::uint32_t at) const {
        Tile t;if(levels==1 && layers==1 && standard==1 && subresources.size()==1 && subresources[0].height==1 && subresources[0].depth==1){t.x=at;return t;}
        const auto span=per_layer();t.layer=span?at/span:0;auto within=span?at%span:at;
        for(std::uint32_t level=0;level<standard;++level){
            const auto& s=subresources[t.layer*levels+level];const auto count=s.width*s.height*s.depth;
            if(within<count){t.level=level;t.x=within%s.width;t.y=(within/s.width)%s.height;t.z=within/(s.width*s.height);return t;}
            within-=count;
        }
        t.level=standard;t.packed=true;t.x=within;return t;
    }
};
D3D12TileLayout d3d12_tile_layout(const D3D12State::Resource& r){
    D3D12TileLayout l;
    if(r.dimension==1){l.standard=1;l.total=static_cast<std::uint32_t>((r.width+65535)/65536);l.subresources.push_back({l.total,1,1,0});l.packed_start.push_back(0xffffffffU);return l;}
    const auto& t=r.reserved->tiling;l.levels=r.levels;l.layers=r.dimension==4?1U:std::max(1U,r.depth);
    l.standard=std::min(t.first_tail_level,r.levels);l.packed=r.levels-l.standard;l.packed_tiles=l.packed?static_cast<std::uint32_t>((t.tail_bytes+65535)/65536):0U;
    // 單層貼圖比一塊磚還小時，後端把唯一的 mip 放在尾段。Direct3D 12 的實作對這種情況有兩種回報：整層算 packed（子資源磚數為 0），
    // 或仍算標準 mip（各方向至少 1 塊磚；AMD 的行為）。應用程式會以第 0 層的 WidthInTiles 把磚序號換算成座標
    //（Forza Horizon 6 對 32×32～128×128 的單層保留貼圖這樣做，寬度為 0 時整數除以零），所以回報為標準 mip；
    // 對映更新在 d3d12_tile_operations 轉成後端的尾段磚。有 mip 鏈的貼圖維持後端的尾段劃分。
    if(r.levels==1 && !l.standard && l.packed_tiles){l.tail_as_standard=l.packed_tiles;l.standard=1;l.packed=0;l.packed_tiles=0;}
    l.subresources.resize(static_cast<std::size_t>(l.levels)*l.layers);l.packed_start.assign(l.layers,0xffffffffU);
    const auto tiles=[](std::uint64_t texels,std::uint32_t shape){return shape?static_cast<std::uint32_t>((texels+shape-1)/shape):0U;};
    std::uint32_t next=0;
    for(std::uint32_t layer=0;layer<l.layers;++layer){
        for(std::uint32_t level=0;level<l.levels;++level){
            auto& s=l.subresources[static_cast<std::size_t>(layer)*l.levels+level];
            if(level>=l.standard){s={0,0,0,0xffffffffU};continue;}
            const std::uint64_t width=std::max<std::uint64_t>(1,r.width>>level),height=std::max(1U,r.height>>level),depth=r.dimension==4?std::max(1U,r.depth>>level):1U;
            s={tiles(width,t.shape[0]),tiles(height,t.shape[1]),std::max(1U,tiles(depth,std::max(1U,t.shape[2]))),next};next+=s.width*s.height*s.depth;
        }
        if(l.packed){l.packed_start[layer]=next;next+=l.packed_tiles;}
    }
    l.total=next;return l;
}
// 依整體磚序號排序後的最終動作（nullopt＝解除對映），合併成後端操作：同一層、同一列（或緩衝的連續範圍）且 heap 磚連續者併成一段。
std::vector<GraphicsTileMapping> d3d12_tile_operations(const D3D12TileLayout& layout,const std::map<std::uint32_t,std::optional<std::uint64_t>>& actions){
    std::vector<GraphicsTileMapping> operations;
    for(const auto& [at,heap_tile]:actions){
        auto t=layout.tile(at);
        // 回報為標準 mip 的尾段：依列優先的磚序號對到後端尾段的磚（後端以 level＝尾段起始層、x＝尾段內序號表示）；
        // 回報的磚數多於尾段磚數時（細長貼圖）對到最後一塊。
        if(layout.tail_as_standard){const auto& s=layout.subresources[static_cast<std::size_t>(t.layer)*layout.levels];
            t.x=std::min((t.z*s.height+t.y)*s.width+t.x,layout.tail_as_standard-1);t.y=0;t.z=0;t.level=0;}
        if(!operations.empty()){
            auto& last=operations.back();
            if(last.map==heap_tile.has_value() && last.level==t.level && last.slice==t.layer && last.origin[1]==t.y && last.origin[2]==t.z && last.size[1]==1 && last.size[2]==1 &&
               last.origin[0]+last.size[0]==t.x && (!heap_tile || *heap_tile==last.heap_tile+last.size[0])){++last.size[0];continue;}
        }
        GraphicsTileMapping o;o.level=t.level;o.slice=t.layer;o.origin={t.x,t.y,t.z};o.size={1,1,1};o.map=heap_tile.has_value();o.heap_tile=heap_tile.value_or(0);operations.push_back(o);
    }
    return operations;
}
// D3D12_TILED_RESOURCE_COORDINATE（X、Y、Z、子資源）與 D3D12_TILE_REGION_SIZE（NumTiles、UseBox、Width、UINT16 Height、UINT16 Depth）
// 指定的磚，依序列出整體磚序號：UseBox 依 X、Y、Z 走訪方塊；否則自起點沿整體順序連續 NumTiles 個（可跨到下一個子資源與 packed 段）。
// size 為空時是 1 個磚。超出資源時回傳假。
bool d3d12_region_tiles(const D3D12TileLayout& l,std::span<const std::uint8_t> coordinate,std::span<const std::uint8_t> size,std::vector<std::uint32_t>& out){
    const auto word=[](std::span<const std::uint8_t> data,std::size_t at,std::size_t width){std::uint32_t value=0;std::memcpy(&value,data.data()+at,width);return value;};
    std::array<std::uint32_t,4> start{};if(coordinate.size()>=16)for(unsigned i=0;i<4;++i)start[i]=word(coordinate,4*i,4);
    std::uint32_t count=1,box=0,width=1,height=1,depth=1;
    if(size.size()>=16){count=word(size,0,4);box=word(size,4,4);width=word(size,8,4);height=word(size,12,2);depth=word(size,14,2);}
    if(box){
        if(std::uint64_t{width}*height*depth>l.total)return false;
        for(std::uint32_t z=0;z<depth;++z)for(std::uint32_t y=0;y<height;++y)for(std::uint32_t x=0;x<width;++x){
            const auto at=l.index(start[3],start[0]+x,start[1]+y,start[2]+z);if(!at)return false;out.push_back(*at);}
        return true;
    }
    const auto first=l.index(start[3],start[0],start[1],start[2]);if(!first || std::uint64_t{*first}+count>l.total)return false;
    for(std::uint32_t i=0;i<count;++i)out.push_back(*first+i);
    return true;
}
// D3D12 上傳與描述元鏡像直接寫入共享記憶體（X64ARM_D3D12_DIRECT_UPLOAD=0 恢復排在命令流中的 staging 複製）。
bool d3d12_direct_uploads(){static const bool value=[] {const auto* text=std::getenv("X64ARM_D3D12_DIRECT_UPLOAD");return !text || std::string_view(text)!="0";}();return value;}
// 需要先前提交已重播完成的方法：呈現與交換鏈緩衝變動、裝置與佇列最後釋放。
// 複製佇列的上傳走獨立通道（X64ARM_D3D12_UPLOAD_LANE=0 關閉，恢復與繪圖共用同一個佇列）。需要非同步提交；同步提交模式不使用。
bool d3d12_upload_lane_enabled(){
    static const bool enabled=[] {const auto on=[](const char* name){const auto* value=std::getenv(name);return value && std::string_view(value)=="1";};
        const auto off=[](const char* name){const auto* value=std::getenv(name);return value && std::string_view(value)=="0";};
        return !off("X64ARM_D3D12_UPLOAD_LANE") && !off("X64ARM_D3D12_ASYNC_SUBMIT") && !on("X64ARM_D3D12_SYNC_SUBMIT");}();
    return enabled;
}
bool d3d12_wait_submitted(){
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D12_WAIT_SUBMITTED");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// CreatePipelineState 子物件的內層結構大小、對齊與在 656 bytes 圖形描述中的位移（依 d3d12.h 的 x64 版面；special 表示需轉換的子物件）。
constexpr std::uint16_t pipeline_stream_special=0xffff,pipeline_stream_invalid=0xfffe;
struct PipelineSubobject {std::uint16_t size,align,offset;};
constexpr std::array<PipelineSubobject,30> pipeline_stream_layout{{
    {8,8,0},{16,8,8},{16,8,24},{16,8,40},{16,8,56},{16,8,72},{16,8,pipeline_stream_special},  // ROOT_SIGNATURE、VS、PS、DS、HS、GS、CS
    {32,8,88},{328,4,120},{4,4,448},{44,4,452},{52,4,496},{16,8,552},          // STREAM_OUTPUT、BLEND、SAMPLE_MASK、RASTERIZER、DEPTH_STENCIL、INPUT_LAYOUT
    {4,4,568},{4,4,572},{36,4,pipeline_stream_special},{4,4,612},{8,4,616},{4,4,624},          // IB_STRIP_CUT_VALUE、PRIMITIVE_TOPOLOGY、RENDER_TARGET_FORMATS、DEPTH_STENCIL_FORMAT、SAMPLE_DESC、NODE_MASK
    {16,8,632},{4,4,648},{56,4,pipeline_stream_special},{24,8,pipeline_stream_special},{0,0,pipeline_stream_invalid},       // CACHED_PSO、FLAGS、DEPTH_STENCIL1、VIEW_INSTANCING、（23 未定義）
    {16,8,pipeline_stream_special},{16,8,pipeline_stream_special},{60,4,pipeline_stream_special},{44,4,pipeline_stream_special},{40,4,pipeline_stream_special},{16,8,pipeline_stream_special}}}; // AS、MS、DEPTH_STENCIL2、RASTERIZER1、RASTERIZER2、SERIALIZED_ROOT_SIGNATURE
bool d3d12_drains(std::string_view symbol){
    return symbol=="Swap.ResizeBuffers" || symbol=="Swap.ResizeBuffers1" ||
        symbol=="Swap.SetFullscreenState" || symbol=="Swap.Release" || symbol=="Device.Release" || symbol=="Queue.Release";
}
// bounded：在途上限，客體提交遠快於重播時讓提交端等候，避免快照無限累積（Present 每幀也會等佇列清空）。
// 只用於呼叫端確定不持圖形鎖的 ExecuteCommandLists（worker 免鎖路徑、已放開鎖的完整路徑）；Signal 可能來自持圖形鎖的
// 協調者本地路徑，等候會與需要圖形鎖的提交執行緒互鎖，因此不設上限（工作本身很小）。
std::uint64_t d3d12_enqueue(D3D12Submitter& submitter,D3D12Submitter::Job job,bool bounded){
    std::uint64_t ticket{};
    {
        std::unique_lock lock(submitter.mutex);
        if(bounded && !submitter.pending_waits && submitter.queued-submitter.finished>=256){
            const auto start=D3D12Submitter::timed()?D3D12Submitter::now_ns():0;
            submitter.idle.wait(lock,[&]{return submitter.pending_waits || submitter.queued-submitter.finished<256;});
            if(start)submitter.stats.enqueue_wait.fetch_add(D3D12Submitter::now_ns()-start,std::memory_order_relaxed);
            D3D12Submitter::stall("guest_queue_limit",start);
        }
        ticket=job.ticket=submitter.queued+1;
        if(gpu_timeline())job.enqueued=gpu_timeline_now();
        if(!job.queue)job.queue=job.arguments[0];
        submitter.jobs.push_back(std::move(job));
        ++submitter.queued;
        if(submitter.jobs.back().dependency)++submitter.pending_waits;
        if(submitter.jobs.back().method==&d3d12_signal_method)submitter.pending_signals.fetch_add(1,std::memory_order_relaxed);
    }
    submitter.wake.notify_one();submitter.idle.notify_all();return ticket;
}
// 等提交執行緒完成到指定排入序號（呼叫端不得持圖形鎖：重播需要它）。
void d3d12_wait_ticket(D3D12Submitter& submitter,std::uint64_t ticket){
    std::unique_lock lock(submitter.mutex);if(submitter.ticket_complete(ticket) || submitter.stalled())return;
    const auto start=D3D12Submitter::timed()?D3D12Submitter::now_ns():0;
    submitter.idle.wait(lock,[&]{return submitter.ticket_complete(ticket) || submitter.stalled();});
    if(start)submitter.stats.drain_wait.fetch_add(D3D12Submitter::now_ns()-start,std::memory_order_relaxed);
    D3D12Submitter::stall("guest_wait_ticket",start);
}
}
void WindowsServices::d3d12_start_submitter(GuestMemory& memory){
    // 診斷關閉非同步重播時，未來的 GPU 等待仍須非同步，呼叫端才能繼續提交生產工作。
    if(d3d12_submitter_)return;
    auto submitter=std::make_shared<D3D12Submitter>();
    submitter->notify=mapping_wake();if(runtime_.host_clock)submitter->local_wake=gpu_signal_wake_;
    struct Start {WindowsServices* self;GuestMemory* memory;D3D12Submitter* submitter;};
    auto start=std::make_unique<Start>(Start{this,&memory,submitter.get()});
    // 重播含大型區域狀態（繪製狀態、根參數、資源快取）並深入 Metal：給 16 MiB 堆疊。
    pthread_attr_t attributes;pthread_attr_init(&attributes);pthread_attr_setstacksize(&attributes,std::size_t{16}<<20);
    const auto created=pthread_create(&submitter->thread,&attributes,[](void* opaque)->void*{
        const std::unique_ptr<Start> start(static_cast<Start*>(opaque));start->self->d3d12_submit_loop(*start->memory,*start->submitter);return nullptr;},start.get());
    pthread_attr_destroy(&attributes);
    if(created!=0)return;
    (void)start.release();submitter->started=true;d3d12_submitter_=std::move(submitter);
}
namespace detail {const char* vcpu_sample_path() noexcept;void vcpu_sample_register_named(unsigned) noexcept;}
void WindowsServices::d3d12_submit_loop(GuestMemory& memory,D3D12Submitter& submitter){
    pthread_setname_np("x64arm.d3d12.submit");pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
    if(detail::vcpu_sample_path())detail::vcpu_sample_register_named(62); // 診斷取樣（X64ARM_TRACE_VCPU_SAMPLES）
    d3d12_worker_context()=true; // 程序事件先暫存於橋接層，下一次協調者端 D3D12 呼叫時併入。
    GuestState idle{};
    auto& stats=submitter.stats;const bool trace=D3D12Submitter::tracing();
    std::uint64_t gpu_reported=0,missing_reported=0;
    std::array<std::uint64_t,9> reported{};auto report_at=trace?D3D12Submitter::now_ns():0;
    for(;;){
        D3D12Submitter::Job job;
        {
            std::unique_lock lock(submitter.mutex);
            auto ready=submitter.jobs.end();
            submitter.wake.wait(lock,[&]{ready=submitter.runnable();return submitter.stopping || ready!=submitter.jobs.end();});
            if(ready==submitter.jobs.end())return;
            job=std::move(*ready);submitter.jobs.erase(ready);
            if(job.dependency)--submitter.pending_waits;
        }
        // 每個工作一層：重播會呼叫 Metal（時間戳、編碼器、呈現），這條執行緒活到程式結束，暫時物件不能留著累積。
        detail::AutoreleaseScope release_pool;
        const bool signal=job.method==&d3d12_signal_method,present=job.method==&d3d12_present_method;
        const auto started=(trace || D3D12Submitter::stall_us())?D3D12Submitter::now_ns():0;const auto waited=graphics_wait_ns();
        const auto replay_from=gpu_timeline()?gpu_timeline_now():0.0;
        if(trace){
            (signal?stats.signals:present?stats.presents:stats.executes).fetch_add(1,std::memory_order_relaxed);
            stats.lists.fetch_add(job.programs.size(),std::memory_order_relaxed);
        }
        // 診斷：X64ARM_D3D12_SUBMIT_DELAY_US=<微秒> 在每個重播工作（命令清單提交）前延遲，放大「ExecuteCommandLists 返回」到「實際重播」的時間差，
        // 用來穩定重現只在重播較慢（著色器快取未熱）時出現的順序問題。只影響時序，不作成績。
        {static const unsigned delay_us=[] {const auto* value=std::getenv("X64ARM_D3D12_SUBMIT_DELAY_US");return value?static_cast<unsigned>(std::strtoul(value,nullptr,10)):0U;}();
            if(delay_us && !signal && !present)std::this_thread::sleep_for(std::chrono::microseconds(delay_us));}
        // 圖形鎖由 invoke_d3d12 入口取得（不在此外層持有），重播才能在命令清單之間讓給等待者。
        d3d12_submit_context()=&job;
        // 相依就緒的 Queue.Wait 通常不必再做事（提交順序已滿足）；牽涉獨立上傳通道時才重播，見 Queue.Wait。
        const bool lane_wait=job.dependency && job.fence && (job.copy_queue || job.fence->upload_lane.load(std::memory_order_acquire));
        try{if(!job.dependency || lane_wait)(void)invoke_d3d12(idle,memory,*job.method);}
        catch(const std::exception& error){
            if(d3d12_){const std::lock_guard lock(d3d12_->notes_mutex);d3d12_->worker_notes.push_back(std::string("d3d12_note=提交執行緒失敗：")+error.what());}
        }
        d3d12_submit_context()=nullptr;
        if(signal)submitter.pending_signals.fetch_sub(1,std::memory_order_release);
        D3D12Submitter::stall(signal?"submit_signal":present?"submit_present":"submit_execute",started);
        if(gpu_timeline())std::fprintf(gpu_timeline(),"J %llx %.6f %.6f %.6f %s %zu %.3f\n",static_cast<unsigned long long>(job.queue),job.enqueued,replay_from,gpu_timeline_now(),
            job.dependency?"wait":signal?"signal":present?"present":job.tiles?"tiles":"execute",job.programs.size(),static_cast<double>(graphics_wait_ns()-waited)*1e-6);
        job.programs.clear();
        // 客體 Reset 交出的快照在此釋放（鎖外解構），不佔客體執行緒的時間。
        if(d3d12_){
            std::vector<std::shared_ptr<const D3D12State::Program>> retired;
            {const std::lock_guard lock(d3d12_->retired_mutex);retired.swap(d3d12_->retired_programs);}
        }
        if(trace){
            const auto finished=D3D12Submitter::now_ns();
            stats.busy.fetch_add(finished-started,std::memory_order_relaxed);stats.lock.fetch_add(graphics_wait_ns()-waited,std::memory_order_relaxed);
            if(finished-report_at>=UINT64_C(5'000'000'000)){
                // GPU 忙碌率：後端以命令緩衝的 GPU 起訖時間累計（statistics 的 opengl_metal_gpu_busy_ns）。遊戲的 CPU 工作主要是
                // 餵飽 GPU，提交執行緒忙碌而 GPU 忙碌率低，表示瓶頸在 CPU 端產生命令的速度。
                // 編碼同步：前端等 Metal 編碼執行緒清空佇列的次數與時間（metal_command_sync_*），量前端被同步方法卡住的程度。
                std::uint64_t gpu_busy=0,gpu_missing=0,sync_waits=0,sync_ns=0,encoders=0,coalesced=0,resource_waits=0,timed=0,encoder_busy=0,encoder_tasks=0,clears_folded=0,clears_encoded=0,gpu_waits=0,gpu_wait_ns=0,submissions=0,inflight_limit=0,inflight_peak=0;std::string breaks;std::array<std::uint64_t,6> draw_ns{};
                if(d3d12_){
                    const std::unique_lock<GraphicsMutex> guard(graphics_mutex());
                    const auto field=[](const std::string& text,std::string_view name)->std::uint64_t{
                        const auto at=text.find(name);return at==std::string::npos?0:std::strtoull(text.c_str()+at+name.size(),nullptr,10);};
                    for(const auto& [id,device]:d3d12_->devices)if(device.native){
                        const auto text=device.native->statistics();gpu_busy+=field(text,"opengl_metal_gpu_busy_ns=");
                        gpu_missing+=field(text,"opengl_metal_gpu_missing=");
                        sync_waits+=field(text,"metal_command_sync_waits=");sync_ns+=field(text,"metal_command_sync_wait_ns=");
                        encoders+=field(text,"opengl_metal_render_encoders=");coalesced+=field(text,"opengl_metal_coalesced_draws=");resource_waits+=field(text,"opengl_metal_resource_waits=");
                        if(const auto at=text.find("opengl_metal_encoder_breaks=");at!=std::string::npos)breaks+=text.substr(at+28,text.find(' ',at)-at-28);
                        timed+=field(text,"metal_draw_timed=");clears_folded+=field(text,"metal_clears_folded=");clears_encoded+=field(text,"metal_clears_encoded=");
                        gpu_waits+=field(text,"opengl_metal_waits=");gpu_wait_ns+=field(text,"opengl_metal_wait_ns=");submissions+=field(text,"opengl_metal_submissions=");
                        inflight_limit=std::max(inflight_limit,field(text,"opengl_metal_inflight_limit="));inflight_peak=std::max(inflight_peak,field(text,"opengl_metal_inflight_peak="));encoder_busy+=field(text,"metal_command_busy_ns=");encoder_tasks+=field(text,"metal_command_tasks=");
                        if(auto at=text.find("metal_draw_ns=");at!=std::string::npos){at+=14;for(auto& value:draw_ns){char* end=nullptr;value+=std::strtoull(text.c_str()+at,&end,10);at=static_cast<std::size_t>(end-text.c_str())+1;}}
                    }
                }
                static std::uint64_t sync_waits_reported=0,sync_ns_reported=0,encoders_reported=0,coalesced_reported=0,resource_waits_reported=0;
                // render encoder 數與合併繪製數、等 GPU 用完資源的次數（區間差）；中斷原因為累計值。
                std::fprintf(stderr,"d3d12_submit_encode 清除累計：併入pass=%llu 獨立pass=%llu 描述元複製：略過=%llu 寫入=%llu\n",static_cast<unsigned long long>(clears_folded),static_cast<unsigned long long>(clears_encoded),
                    static_cast<unsigned long long>(stats.copy_skipped.exchange(0)),static_cast<unsigned long long>(stats.copy_written.exchange(0)));
                {
                    // 編碼執行緒等 GPU 完成（在途命令緩衝達上限或同步讀回）的次數與時間占比，以及提交的命令緩衝數。
                    static std::uint64_t waits_reported=0,wait_ns_reported=0,submissions_reported=0;
                    std::fprintf(stderr,"d3d12_submit_gpu 提交命令緩衝=%llu 等GPU=%llu次/%.1f%% 在途上限=%llu 峰值=%llu\n",static_cast<unsigned long long>(submissions-submissions_reported),
                        static_cast<unsigned long long>(gpu_waits-waits_reported),static_cast<double>(gpu_wait_ns-wait_ns_reported)*100.0/static_cast<double>(finished-report_at),
                        static_cast<unsigned long long>(inflight_limit),static_cast<unsigned long long>(inflight_peak));
                    waits_reported=gpu_waits;wait_ns_reported=gpu_wait_ns;submissions_reported=submissions;
                }
                std::fprintf(stderr,"d3d12_submit_encode 編碼器=%llu 合併繪製=%llu 資源等待=%llu 中斷累計=%s\n",static_cast<unsigned long long>(encoders-encoders_reported),
                    static_cast<unsigned long long>(coalesced-coalesced_reported),static_cast<unsigned long long>(resource_waits-resource_waits_reported),breaks.c_str());
                encoders_reported=encoders;coalesced_reported=coalesced;resource_waits_reported=resource_waits;
                {
                    // 編碼端每次繪製的分段時間（區間差）：準備、管線、取得 encoder、狀態、綁定、繪製呼叫。
                    static std::uint64_t timed_reported=0;static std::array<std::uint64_t,6> draw_ns_reported{};
                    const auto count=static_cast<double>(std::max<std::uint64_t>(1,timed-timed_reported));std::array<double,6> part{};double total=0;
                    for(std::size_t i=0;i<part.size();++i){part[i]=static_cast<double>(draw_ns[i]-draw_ns_reported[i])/count/1000.0;total+=part[i];}
                    // 編碼執行緒整體忙碌（執行排入工作的時間）與其中 graphics_draw 所占比例。
                    static std::uint64_t busy_reported=0,tasks_reported=0;const double span=static_cast<double>(finished-report_at);
                    const double busy=static_cast<double>(encoder_busy-busy_reported),draw_total=total*1000.0*count;
                    std::fprintf(stderr,"d3d12_submit_encode_draw 每次繪製µs：準備=%.2f 管線=%.2f encoder=%.2f 狀態=%.2f 綁定=%.2f 繪製=%.2f 合計=%.2f；編碼執行緒忙碌=%.1f%% 其中繪製=%.1f%% 工作數=%llu\n",
                        part[0],part[1],part[2],part[3],part[4],part[5],total,busy*100.0/span,busy>0?draw_total*100.0/busy:0.0,static_cast<unsigned long long>(encoder_tasks-tasks_reported));
                    timed_reported=timed;draw_ns_reported=draw_ns;busy_reported=encoder_busy;tasks_reported=encoder_tasks;
                }
                const bool gpu_valid=gpu_busy>=gpu_reported && gpu_missing==missing_reported;
                char gpu_text[40]="N/A";
                if(gpu_valid)std::snprintf(gpu_text,sizeof(gpu_text),"%.1f%%",static_cast<double>(gpu_busy-gpu_reported)*100.0/static_cast<double>(finished-report_at));
                gpu_reported=gpu_busy;missing_reported=gpu_missing;
                const auto sync_waits_delta=sync_waits>=sync_waits_reported?sync_waits-sync_waits_reported:0;sync_waits_reported=sync_waits;
                const auto sync_ns_delta=sync_ns>=sync_ns_reported?sync_ns-sync_ns_reported:0;sync_ns_reported=sync_ns;
                {
                    const auto draws=static_cast<double>(std::max<std::uint64_t>(1,stats.draws.load(std::memory_order_relaxed)));
                    const auto us=[&](std::atomic<std::uint64_t>& value){return static_cast<double>(value.exchange(0))/draws/1000.0;};
                    const double vs=us(stats.draw_vs),ps=us(stats.draw_ps),setup=us(stats.draw_setup),fill=us(stats.draw_fill),post=us(stats.draw_post),wait=us(stats.draw_fill_wait);
                    std::fprintf(stderr,"d3d12_submit_draw 每次繪製µs：VS綁定=%.2f PS綁定=%.2f 其他=%.2f 池複製=%.2f 等池格=%.2f 排入=%.2f 不含等待合計=%.2f\n",vs,ps,setup,fill,wait,post,vs+ps+setup+fill+post);
                }
                std::fprintf(stderr,"d3d12_submit_mirror 直寫=%llu 更新=%llu次 項目=%llu 時間=%.1f%%\n",static_cast<unsigned long long>(stats.mirror_direct.exchange(0)),static_cast<unsigned long long>(stats.mirror_calls.exchange(0)),
                    static_cast<unsigned long long>(stats.mirror_items.exchange(0)),static_cast<double>(stats.mirror.exchange(0))*100.0/static_cast<double>(finished-report_at));
                std::fprintf(stderr,"d3d12_submit_mirror 其餘項目：常數=%llu 空=%llu 未發布=%llu 資源會更換=%llu 有在途更新=%llu\n",static_cast<unsigned long long>(stats.mirror_kinds[0].exchange(0)),
                    static_cast<unsigned long long>(stats.mirror_kinds[1].exchange(0)),static_cast<unsigned long long>(stats.mirror_kinds[2].exchange(0)),
                    static_cast<unsigned long long>(stats.mirror_kinds[3].exchange(0)),static_cast<unsigned long long>(stats.mirror_kinds[4].exchange(0)));
                std::fprintf(stderr,"d3d12_submit_work GPU忙碌=%s 編碼同步=%llu次/%.1f%% 繪製=%llu 描述元表逐項=%llu 上傳範圍掃描=%llu UAV清除=%llu次/%.1fMB 緩衝紋理複製=%llu 綁定參數重做=%llu/%llu\n",gpu_text,
                    static_cast<unsigned long long>(sync_waits_delta),static_cast<double>(sync_ns_delta)*100.0/static_cast<double>(finished-report_at),
                    static_cast<unsigned long long>(stats.draws.exchange(0)),
                    static_cast<unsigned long long>(stats.table_entries.exchange(0)),static_cast<unsigned long long>(stats.upload_steps.exchange(0)),
                    static_cast<unsigned long long>(stats.uav_clears.exchange(0)),static_cast<double>(stats.uav_clear_bytes.exchange(0))/1e6,static_cast<unsigned long long>(stats.texture_copies.exchange(0)),
                    static_cast<unsigned long long>(stats.bind_resolved.exchange(0)),static_cast<unsigned long long>(stats.bind_steps.exchange(0)));
                const std::array<std::uint64_t,9> now{stats.busy.load(),stats.lock.load(),stats.executes.load(),stats.lists.load(),stats.signals.load(),
                    stats.presents.load(),stats.present_wait.load(),stats.enqueue_wait.load(),stats.drain_wait.load()};
                std::array<double,9> d{};for(std::size_t i=0;i<d.size();++i)d[i]=static_cast<double>(now[i]-reported[i]);
                const double span=static_cast<double>(finished-report_at);
                std::fprintf(stderr,"d3d12_submit 區間=%.1f 秒 忙碌=%.1f%% 其中等圖形鎖=%.1f%% 提交=%llu 清單=%llu Signal=%llu Present=%llu "
                    "客體等待：在途Present=%.0f ms 佇列上限=%.0f ms 清空=%.0f ms\n",span/1e9,d[0]*100.0/span,d[1]*100.0/span,
                    static_cast<unsigned long long>(now[2]-reported[2]),static_cast<unsigned long long>(now[3]-reported[3]),
                    static_cast<unsigned long long>(now[4]-reported[4]),static_cast<unsigned long long>(now[5]-reported[5]),d[6]/1e6,d[7]/1e6,d[8]/1e6);
                reported=now;report_at=finished;
            }
        }
        {
            const std::lock_guard lock(submitter.mutex);++submitter.finished;
            if(job.ticket==submitter.done+1){
                ++submitter.done;
                while(submitter.completed.erase(submitter.done+1))++submitter.done;
            }else submitter.completed.insert(job.ticket);
            if(present && submitter.presents)--submitter.presents;
        }
        submitter.idle.notify_all();
        // 新登記的完成通知：喚醒閒置等待中的協調者，讓等 fence 事件的客體不必等到下一個計時器。
        // 只在協調者正閒置等待時推進共用喚醒（見 GpuSignalWake）；X64ARM_GPU_SIGNAL_IDLE_POLL=0 恢復每個 Signal 都推進。
        if(signal && submitter.notify){
            const bool waiting=!submitter.local_wake || submitter.local_wake->raise();
            const bool quiet=gpu_signal_alternating()?graphics_alternate("gpu_quiet",gpu_signal_idle_poll()):gpu_signal_idle_poll();
            if(waiting || !quiet)submitter.notify->notify();
        }
    }
}
void WindowsServices::d3d12_drain(){
    if(!d3d12_submitter_)return;auto& submitter=*d3d12_submitter_;
    std::unique_lock lock(submitter.mutex);const auto target=submitter.queued;
    // 佇列中只剩被相依擋住的工作（等客體之後才會發出的 fence）、且沒有工作正在重播時不再等：呼叫端（協調者）停在這裡，
    // 客體就永遠發不出那個 fence（電馭叛客在 ResizeBuffers／Release 前卡死，主執行緒與提交執行緒互等）。
    const auto settled=[&]{return submitter.done>=target || submitter.stalled();};
    if(settled())return;
    const auto start=D3D12Submitter::timed()?D3D12Submitter::now_ns():0;
    submitter.idle.wait(lock,settled);
    if(start)submitter.stats.drain_wait.fetch_add(D3D12Submitter::now_ns()-start,std::memory_order_relaxed);
    D3D12Submitter::stall("guest_drain",start);
}
// D3D12 物件的 COM 參照計數放在客體物件內（X64ARM_D3D12_OBJECT_REFERENCES）：AddRef 與非最後一次 Release 由客體常式
// D3D12ObjectAddRef／D3D12ObjectRelease 以原子指令完成，不離開原生碼；最後一次 Release 尾跳服務，在協調者銷毀物件。
// floor 的意義同 guest_reference::adjust（1＝只做非最後一次 Release）。
namespace {
std::optional<std::uint32_t> d3d12_adjust_references(GuestMemory& memory,std::uint64_t object,bool increment,std::uint32_t floor=0){
    return detail::guest_reference::adjust(memory,object+X64ARM_D3D12_OBJECT_REFERENCES,increment,floor);
}
}
// Benchmark 期間 Resource.AddRef／Release 每秒約上千次，原本每次全停。呼叫端持共用映射鎖＋圖形鎖；
// 物件表的增刪只在全停或獨占映射鎖下發生，這裡只改既有物件的計數。
bool WindowsServices::d3d12_worker_reference(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(x86_ || !d3d12_)return false;
    const WindowsCall arg(state,memory,service);const bool add=service.symbol.ends_with(".AddRef");
    const auto found=d3d12_->objects.find(arg(0));if(found==d3d12_->objects.end())return false;
    // worker 間以原子操作改計數，不取圖形鎖（重播在協調者上不全停時仍可進行）；物件表增刪只在全停或獨占映射鎖下。
    const auto count=d3d12_adjust_references(memory,arg(0),add,1);
    if(!count)return false;
    arg.return_to(state,*count);return true;
}
// GetDevice(riid, ppvDevice)：只讀物件表、比對裝置的介面鏈，對所屬裝置加一個參照並把同一個物件位址寫回 8 位元組，與完整路徑的
// query 相同（不建立物件、不碰後端）。FH6 遊玩中工作執行緒每秒約 120 次 DescriptorHeap.GetDevice，原本每次全停（每次約 330 µs，
// 6 vCPU 下佔牆鐘近 4%）。指標為空、介面不符、輸出頁需私有化或物件不在表內時交回協調者，此時尚未改動任何狀態。
// 交換鏈的 GetDevice 回傳的是建立它的命令佇列，由協調者本地路徑處理。
bool WindowsServices::d3d12_worker_pipeline(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service,
                                           std::shared_lock<detail::ParallelMappingLock>& mapping){
    if(x86_ || !d3d12_)return false;
    const WindowsCall arg(state,memory,service);
    const auto self=arg(0);auto description=arg(1);auto symbol=service.symbol;
    const auto found=d3d12_->objects.find(self);if(found==d3d12_->objects.end())return false;
    auto device=self;
    if(symbol.starts_with("PipelineLibrary.")){
        const auto library=d3d12_->libraries.find(self);
        if(library==d3d12_->libraries.end() || !arg(1) || !arg(2))return false;
        const auto name=read_utf16(memory,GuestAddress{arg(1)},32768);
        if(symbol=="PipelineLibrary.StorePipeline"){
            // 與完整路徑相同：名稱不可重複，庫持有 PSO 參照。不合法的 PSO 由完整路徑回報。
            const auto pipeline=d3d12_->objects.find(arg(2));
            if(pipeline==d3d12_->objects.end() || pipeline->second.kind!=Kind::Pipeline ||
               detail::guest_reference::count(memory,arg(2)+X64ARM_D3D12_OBJECT_REFERENCES)==UINT32_MAX)return false;
            const std::lock_guard lock(d3d12_->library_mutex);
            const auto [slot,added]=library->second.try_emplace(name,arg(2));
            if(added)try{(void)d3d12_adjust_references(memory,arg(2),true);}catch(...){library->second.erase(slot);throw;}
            arg.return_to(state,added?0U:0x80070057U);return true;
        }
        const auto out=arg(4);bool known=false;
        {const std::lock_guard lock(d3d12_->library_mutex);known=library->second.contains(name);}
        if(!known){
            // 找不到名稱（程式接著自行建立管線）：清空輸出並回 E_INVALIDARG，與完整路徑相同。
            if(out){if(memory.native_private_span(GuestAddress{out},8,2).empty())return false;memory.store(GuestAddress{out},64,0);}
            arg.return_to(state,0x80070057U);return true;
        }
        device=found->second.device;description=arg(2);
        symbol=symbol=="PipelineLibrary.LoadGraphicsPipeline"?"Device.CreateGraphicsPipelineState":
            symbol=="PipelineLibrary.LoadComputePipeline"?"Device.CreateComputePipelineState":"Device.CreatePipelineState";
    }
    const auto owner=d3d12_->devices.find(device);if(owner==d3d12_->devices.end() || !owner->second.native || !description)return false;
    const auto quad=[&](std::uint64_t at){return static_cast<std::uint64_t>(memory.load(GuestAddress{at},64));};
    pipeline_shader_prepare::Items items;
    const auto add=[&](std::uint32_t stage,std::uint64_t at){
        const auto address=quad(at),size=quad(at+8);if(!address || !size)return true;
        if(size>16U*1024U*1024U)return false;
        pipeline_shader_prepare::Item item;item.stage=stage;item.address=address;item.code.resize(static_cast<std::size_t>(size));
        memory.read(GuestAddress{address},item.code);items.push_back(std::move(item));return true;
    };
    if(symbol=="Device.CreateComputePipelineState"){if(!add(5,description+8))return false;}
    else if(symbol=="Device.CreateGraphicsPipelineState"){
        for(const auto& [stage,offset]:{std::pair{0U,8U},std::pair{1U,24U},std::pair{4U,40U},std::pair{3U,56U},std::pair{2U,72U}})if(!add(stage,description+offset))return false;
    }else{
        const auto size=quad(description),stream=quad(description+8);
        if(!stream || !size || size>(UINT64_C(1)<<20))return false;
        // 只取著色器子物件；內容驗證與錯誤回報留給建立流程。
        for(std::uint64_t at=0;at+4<=size;){
            const auto type=static_cast<std::uint32_t>(memory.load(GuestAddress{stream+at},32));
            if(type>=pipeline_stream_layout.size() || pipeline_stream_layout[type].offset==pipeline_stream_invalid)return false;
            const auto& sub=pipeline_stream_layout[type];const auto inner=(at+4+sub.align-1U)&~std::uint64_t{sub.align-1U};
            if(inner+sub.size>size)return false;
            // VS、PS、DS、HS、GS、CS 與 AS、MS。
            const auto stage=type==1?0U:type==2?1U:type==3?4U:type==4?3U:type==5?2U:type==6?5U:type==24?8U:type==25?7U:UINT32_MAX;
            if(stage!=UINT32_MAX && !add(stage,stream+inner))return false;
            at=(inner+sub.size+7U)&~UINT64_C(7);
        }
    }
    if(items.empty())return false;
    const auto native=owner->second.native;const auto teb=state.gs_base;
    // 以下不碰客體與服務狀態：放開映射鎖，取回期間不擋住其他執行緒的服務。
    mapping.unlock();
    const detail::AutoreleaseScope release_pool;
    std::vector<NativeGraphics::GraphicsShaderRequest> requests;requests.reserve(items.size());
    for(const auto& item:items)requests.push_back({item.stage,item.code});
    auto shaders=native->graphics_shaders_prepared(requests);if(shaders.size()!=items.size())return false;
    for(std::size_t i=0;i<items.size();++i)items[i].shader=std::move(shaders[i]);
    pipeline_shader_prepare::put(this,teb,std::move(items));
    return false;
}
bool WindowsServices::d3d12_worker_get_device(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(x86_ || !d3d12_)return false;
    const WindowsCall arg(state,memory,service);
    const auto self=arg(0),riid=arg(1),out=arg(2);
    if(!riid || !out || memory.is_copy_on_write(GuestAddress{out}) || memory.is_copy_on_write(GuestAddress{out+7}))return false;
    const auto found=d3d12_->objects.find(self);if(found==d3d12_->objects.end() || found->second.kind==Kind::SwapChain)return false;
    const auto device=found->second.kind==Kind::Device?self:found->second.device;
    const auto owner=device==self?found:d3d12_->objects.find(device);
    if(owner==d3d12_->objects.end() || owner->second.kind!=Kind::Device)return false;
    const auto iid=read_guid(memory,riid);bool match=iid==iid_unknown;
    if(!match)if(const auto* item=info_of(Kind::Device))for(const auto name:item->chain)if(const auto* abi=d3d12abi::find_interface(name);abi && abi->iid==iid){match=true;break;}
    if(!match)return false;
    if(detail::guest_reference::count(memory,device+X64ARM_D3D12_OBJECT_REFERENCES)==UINT32_MAX)return false;
    // 先寫輸出再加計數：寫入失敗（例外）時由呼叫端交回協調者重做，計數不會多加一次。
    memory.store(GuestAddress{out},64,device);
    (void)d3d12_adjust_references(memory,device,true);
    arg.return_to(state,0);return true;
}
// Benchmark 期間 Resource.Map／Unmap 每秒各數百次原本全停。零複製資源（UPLOAD／READBACK）沒有待完成的 GPU 寫入時，
// Map 只把客體位址寫到輸出指標；等 GPU、讀回與輸出落在寫入時複製頁（共用映射鎖下不得私有化）時交回協調者，未改任何狀態。
// 零複製資源的 Map 不等尚未完成的 GPU 寫入與提交重播。D3D12 的 Map 本身不同步，應用程式以 fence 判斷哪一段可讀；
// 零複製資源的 GPU 寫入完成時直接對 CPU 可見，fence 也在完成後才發出。原本讀回資源的 Map 會持圖形鎖等整個 GPU，
// 連帶卡住提交執行緒與其他需鎖呼叫（電馭判客 Benchmark +2.7%）。X64ARM_D3D12_MAP_NO_WAIT=0 恢復等待，對照用。
static bool d3d12_map_no_wait(){static const bool value=[] {const auto* text=std::getenv("X64ARM_D3D12_MAP_NO_WAIT");return !text || std::string_view(text)!="0";}();return value;}
bool WindowsServices::d3d12_worker_map(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    if(x86_ || !d3d12_)return false;
    const WindowsCall arg(state,memory,service);
    const auto found=d3d12_->resources.find(arg(0));if(found==d3d12_->resources.end())return false;
    if(service.symbol=="Resource.Unmap"){arg.return_to(state,0);return true;}
    auto& r=found->second;
    // CPU 可見堆積上的不透明紋理：ppData 為 NULL 只是宣告要以 Write／ReadFromSubresource 存取（與完整路徑相同直接回 S_OK）。
    //《古墓奇兵：暗影》載入期間約 8.5 萬次原本每次全停。
    if(r.cpu_texture() && !arg(3)){arg.return_to(state,0);return true;}
    if(const auto out=arg(3);out && (memory.is_copy_on_write(GuestAddress{out}) || memory.is_copy_on_write(GuestAddress{out+7})))return false;
    {
        // 只清除已完成的寫入旗標；未完成時交回協調者路徑等 GPU。
        const std::lock_guard lock(d3d12_->resource_lock(arg(0)));
        const bool no_wait=r.host_shared && d3d12_map_no_wait();
        if(!r.cpu || (!no_wait && r.gpu_writes && !r.gpu_writes->load(std::memory_order_acquire)) || (r.reads_back() && r.gpu && !r.host_shared))return false;
        if(!no_wait && r.submit_ticket && d3d12_submitter_){const std::lock_guard pending(d3d12_submitter_->mutex);if(!d3d12_submitter_->ticket_complete(r.submit_ticket))return false;}
        if(!r.gpu_writes || r.gpu_writes->load(std::memory_order_acquire))r.gpu_writes.reset();
    }
    if(const auto out=arg(3))memory.store(GuestAddress{out},64,r.cpu);
    arg.return_to(state,0);return true;
}
// 呼叫端已持共用映射鎖。兩種 worker 入口與協調者沿用同一描述元操作。
bool WindowsServices::d3d12_worker_descriptor_transfer(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    static const bool fast=[] {
        const auto* value=std::getenv("X64ARM_D3D12_DESCRIPTOR_FAST");
        return !value || std::string_view(value)!="0";
    }();
    if(!fast || !d3d12_)return false;
    const auto transfer=d3d12_descriptor_transfer(service.symbol.substr(7));
    if(transfer==DescriptorTransfer::None)return false;
    const auto found=d3d12_->objects.find(state.reg(Gpr::Rcx));
    if(found==d3d12_->objects.end() || found->second.kind!=Kind::Device)return false;
    static const bool mapped=[] {
        const auto* value=std::getenv("X64ARM_D3D12_DESCRIPTOR_MAPPED_FRAME");
        return !value || std::string_view(value)!="0";
    }();
    const auto sp=state.reg(Gpr::Rsp);
    if(mapped && sp%16==8){
        // 單頁同時有讀寫權限時，一次核對返回槽、呼叫者保留區與堆疊引數。
        // 跨頁或權限分段時，沿 WindowsCall 逐區段核對。
        const auto frame=memory.native_window(GuestAddress{sp},3U);
        const auto extent=40U+8U*(std::max(service.arguments,4U)-4U);
        if(frame.after>=extent){
            DescriptorArguments arguments{state.reg(Gpr::Rdx),state.reg(Gpr::R8),state.reg(Gpr::R9)};
            if(transfer==DescriptorTransfer::Ranges)
                std::memcpy(arguments.data()+3,frame.data+40,3*sizeof(std::uint64_t));
            d3d12_transfer_descriptors(*d3d12_,d3d12_submitter_.get(),memory,arguments,transfer);
            std::memcpy(&state.rip.value,frame.data,sizeof(state.rip.value));
            state.reg(Gpr::Rsp)=sp+8;
            state.reg(Gpr::Rax)=0;
            return true;
        }
    }
    const WindowsCall call(state,memory,service);
    d3d12_transfer_descriptors(*d3d12_,d3d12_submitter_.get(),memory,d3d12_descriptor_arguments(call,transfer),transfer);
    call.return_to(state,0);
    return true;
}
namespace detail {bool guarded_host_copy(void* destination,const void* source,std::size_t size) noexcept;}
namespace {
// 重播時的客體記憶體存取。提交執行緒是宿主執行緒：不持映射共用鎖，全停時也不暫停，協調者與 worker 改映射（VirtualFree、
// 保護變更、寫入時複製私有化）可與它同時進行。此時查區域表會拿到已失效的 Region（其 backing 可能已 munmap，FH6 r38 宿主
// SIGSEGV），還可能把失效指標寫回共用的位址快取。因此提交執行緒不查區域表，改經原生 MMU 視窗（宿主位址＝視窗基底＋客體位址，
// 別名與 backing 共用實體頁）做受保護複製：已釋放或已撤銷的範圍回報失敗，依 MemoryFault 處理（上傳略過、保留原內容，與實體
// GPU 讀到已釋放記憶體時不讓 CPU 端崩潰相同）。不退回區域表：視窗失敗正是映射同時變動的時候。唯讀別名（寫入時複製等）的寫入同樣
// 回報失敗。客體執行緒的同步路徑照舊使用 GuestMemory；視窗未啟用時（X64ARM_NATIVE_MMU=0）也沿用原介面。
struct D3D12GuestAccess {
    GuestMemory& memory;bool submitter;
    std::uint8_t* window(std::uint64_t at,std::size_t size) const noexcept {
        const auto base=memory.native_mmu_base_address()[0];
        if(!submitter || !base || at>=GuestMemory::native_mmu_window || size>GuestMemory::native_mmu_window-at || !memory.native_mmu_contains(base+at))return nullptr;
        // 工作集監看下尚未觸及的頁在視窗內不可存取：先以宿主存取的契約開啟，否則上傳會被誤判成已撤除而略過。
        if(memory.native_watch_direct())memory.native_watch_host_access(GuestAddress{at},size);
        return reinterpret_cast<std::uint8_t*>(base+at);
    }
    [[noreturn]] static void fail(std::uint64_t at,std::size_t size,Access access){
        static std::atomic<unsigned> reported{};
        if(reported.fetch_add(1,std::memory_order_relaxed)<8)
            std::fprintf(stderr,"[d3d12_submit_guard] 提交執行緒%s的客體記憶體已撤除 address=0x%llx size=%zu\n",access==Access::Write?"寫入":"讀取",static_cast<unsigned long long>(at),size);
        throw MemoryFault(GuestAddress{at},access,size,"提交執行緒存取的客體記憶體已撤除");
    }
    void read(GuestAddress at,std::span<std::uint8_t> out) const {
        if(out.empty())return;
        if(auto* host=window(at.value,out.size())){if(!detail::guarded_host_copy(out.data(),host,out.size()))fail(at.value,out.size(),Access::Read);return;}
        memory.read(at,out);
    }
    void write(GuestAddress at,std::span<const std::uint8_t> in) const {
        if(in.empty())return;
        if(auto* host=window(at.value,in.size())){if(!detail::guarded_host_copy(host,in.data(),in.size()))fail(at.value,in.size(),Access::Write);return;}
        memory.write(at,in);
    }
    std::uint64_t load(GuestAddress at,std::uint8_t bits) const {
        if(!submitter)return memory.load(at,bits);
        std::uint64_t value=0;read(at,{reinterpret_cast<std::uint8_t*>(&value),std::size_t{bits}/8U});return value;
    }
    void store(GuestAddress at,std::uint8_t bits,std::uint64_t value) const {
        if(!submitter){memory.store(at,bits,value);return;}
        write(at,{reinterpret_cast<const std::uint8_t*>(&value),std::size_t{bits}/8U});
    }
};
}
// 診斷：X64ARM_TRACE_D3D12_MEMORY=秒，依類別列出目前資源與堆積的數量和大小；在建立資源時檢查間隔（全停中，資源表不會變動）。
// 保留緩衝另列已對映的磚：整塊實體配置與實際用量的差距就是可省的記憶體。
namespace {
template<class Describe> void d3d12_trace_memory(D3D12State& bridge,NativeGraphics& native,const Describe& describe){
    static const double interval=[]{const char* value=std::getenv("X64ARM_TRACE_D3D12_MEMORY");return value?std::strtod(value,nullptr):0.0;}();
    if(!(interval>0))return;
    static auto reported=std::chrono::steady_clock::now();const auto now=std::chrono::steady_clock::now();
    if(std::chrono::duration<double>(now-reported).count()<interval)return;
    reported=now;
    struct Sum {std::uint64_t count{},bytes{},mapped{},times{};};std::map<std::string,Sum> rows;
    for(const auto& [object,r]:bridge.resources){
        (void)object;std::string key=r.reserved?"保留":r.placed?"堆積內":"獨立";key+=r.dimension==1?" 緩衝":" 貼圖";key+=" heap="+std::to_string(r.heap_type);
        if(r.reserved && r.dimension==1){
            // 對映型態：未對映、從第 0 塊起連續（前段）、全部、有空洞。前段可只配置已對映的長度。
            const auto total=static_cast<std::uint32_t>((r.width+65535)/65536);std::uint32_t high=0;
            for(const auto& [tile,where]:r.reserved->tiles){(void)where;high=std::max(high,tile+1);}
            const auto count=static_cast<std::uint32_t>(r.reserved->tiles.size());
            key+=!count?" 未對映":count!=high?" 有空洞":high==total?" 全部":" 前段";if(r.width<=65536)key+=" 單磚";if(r.flags&4U)key+=" UAV";if(r.reserved->viewed)key+=" 有檢視";if(!r.reserved->host_pages)key+=" 整塊配置";
        }
        if(r.reserved && r.reserved->replaced>1){
            // 重複更換底層緩衝的保留緩衝：依次數分組，看成本是否集中在少數緩衝。
            const auto times=r.reserved->replaced;auto& row=rows[std::string("更換緩衝 ")+(times<4?"2～3":times<8?"4～7":times<16?"8～15":times<64?"16～63":"64 以上")+" 次"];
            ++row.count;row.bytes+=r.width;row.mapped+=std::uint64_t{r.reserved->tiles.size()}*65536;row.times+=times;
        }
        if(r.dimension!=1)key+=(r.flags&2U)?" 深度":(r.flags&1U)?" 渲染目標":(r.flags&4U)?" UAV":"";else if(r.host_shared)key+=" 免複製";
        auto& row=rows[key];++row.count;
        row.bytes+=r.dimension==1?(r.width+4095)&~UINT64_C(4095):native.graphics_resource_allocation(describe(r.dimension,r.width,r.height,r.depth,r.levels,r.format,r.samples,r.flags)).size;
        if(r.reserved)row.mapped+=std::uint64_t{r.reserved->tiles.size()}*65536;
    }
    for(const auto& [object,heap]:bridge.memory_heaps){(void)object;auto& row=rows["堆積 type="+std::to_string(heap.type)+(heap.gpu?" GPU":"")];++row.count;row.bytes+=heap.size;}
    const std::lock_guard events_lock(d3d12_tile_events_lock());
    for(const auto& [key,event]:d3d12_tile_events())std::fprintf(stderr,"[d3d12_memory] 對映事件 %s 次數=%llu 項目=%llu 毫秒=%.1f\n",key.c_str(),static_cast<unsigned long long>(event.count),
        static_cast<unsigned long long>(event.items),static_cast<double>(event.ns)/1e6);
    for(const auto& [key,row]:rows)std::fprintf(stderr,"[d3d12_memory] %s 數量=%llu MiB=%llu 已對映MiB=%llu 次數=%llu\n",key.c_str(),static_cast<unsigned long long>(row.count),
        static_cast<unsigned long long>(row.bytes>>20),static_cast<unsigned long long>(row.mapped>>20),static_cast<unsigned long long>(row.times));
}
}
std::optional<std::uint32_t> WindowsServices::invoke_d3d12(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    // 提交執行緒重播（d3d12_submit_context）沒有客體呼叫框架：參數取自工作，不核對堆疊、不寫回返回值。
    auto* const submit_job=static_cast<D3D12Submitter::Job*>(d3d12_submit_context());
    if(!submit_job && d3d12_worker_context() && d3d12_unlocked_call() && service.symbol.starts_with("Device.") &&
       d3d12_worker_descriptor_transfer(state,memory,service))return std::nullopt;
    std::optional<WindowsCall> call;if(!submit_job)call.emplace(state,memory,service);
    const auto arg=[&](unsigned index)->std::uint64_t{return call?(*call)(index):submit_job->arguments[index&3U];};
    // d3d12.lib 以序號 101 匯入 D3D12CreateDevice。
    const std::string_view symbol=service.symbol=="#101"?"D3D12CreateDevice":service.symbol;
    // 圖形鎖：提交執行緒在鎖內重播，改動橋接層表格或後端的呼叫都與它串行化；worker 上不取鎖的方法（d3d12_unlocked_call）除外。
    // 需要先前提交已重播的方法（Present 等）先在鎖外等提交佇列清空：它們只走完整路徑，呼叫端不持圖形鎖。
    if(!submit_job && !d3d12_worker_context() && d3d12_drains(symbol))d3d12_drain();
    if(!submit_job && symbol=="Resource.Map" && d3d12_submitter_ && d3d12_){
        std::uint64_t ticket{};
        if(const auto found=d3d12_->resources.find(arg(0));found!=d3d12_->resources.end()){const std::lock_guard lock(d3d12_->resource_lock(found->first));if(!(found->second.host_shared && d3d12_map_no_wait()))ticket=found->second.submit_ticket;}
        if(ticket)d3d12_wait_ticket(*d3d12_submitter_,ticket);
    }
    std::unique_lock<GraphicsMutex> graphics_guard(graphics_mutex(),std::defer_lock);
    if(!d3d12_unlocked_call()){
        const auto waiting=!submit_job && D3D12Submitter::stall_us()?D3D12Submitter::now_ns():0;
        lock_graphics(graphics_guard);
        D3D12Submitter::stall("guest_graphics_lock",waiting);
    }
    // 診斷：X64ARM_TRACE_GRAPHICS_ERRORS 時列出回傳失敗 HRESULT 的 D3D12 方法（32 位元且最高位元為 1 的回傳值）。
    static const bool trace_graphics_errors=std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS")!=nullptr;
    // 診斷：X64ARM_TRACE_D3D12 時即時列出未支援方法、無效錄製、重播失敗與 ExecuteIndirect 參數（有數量上限）。
    static const bool trace_d3d12=std::getenv("X64ARM_TRACE_D3D12")!=nullptr;
    // 診斷：重播中需要等 GPU 完成的同步讀回次數（依命令），隨 X64ARM_TRACE_GRAPHICS_STATS 的 Present 統計輸出。
    static std::map<std::string,std::uint64_t> sync_reads;
    const auto count_sync=[&](const char* why){static const bool on=std::getenv("X64ARM_TRACE_GRAPHICS_STATS")!=nullptr;if(on)++sync_reads[why];};
    // 診斷：同一統計開關下累計 UPLOAD 堆積每次重播實際上傳的位元組（依綁定來源），鍵前綴 upload_bytes_。
    static const bool trace_stats_uploads=std::getenv("X64ARM_TRACE_GRAPHICS_STATS")!=nullptr;
    // 診斷：X64ARM_TRACE_D3D12_FRAME_DRAWS=1 每次 Present 輸出期間重播的繪製數（直接、GPU 間接、運算、述詞略過、零元素）
    // 與直接繪製的元素總數，用來分辨幾何缺漏發生在客體送出的命令（數量變動）或後端繪製結果（數量不變）。
    static const bool trace_frame_draws=std::getenv("X64ARM_TRACE_D3D12_FRAME_DRAWS")!=nullptr;
    static const bool trace_resource_lifetime=std::getenv("X64ARM_TRACE_D3D12_RESOURCE_LIFETIME")!=nullptr;
    static std::array<std::atomic<std::uint64_t>,6> frame_draws{};
    // 同一診斷另記每幀寬度 960 以上視埠的最小寬高（動態解析度的實際渲染尺寸）。
    static std::atomic<std::uint64_t> frame_viewport{UINT64_MAX};
    // 診斷（X64ARM_TRACE_D3D12_READBACK）：本幀已重播的提交中被 GPU 寫入（UAV／複製目的）的資源，只由重播端讀寫。
    static std::set<std::uint64_t> frame_written;
    const auto order_window=[]{return d3d12_order_trace();};
    static std::atomic<unsigned> trace_lines{};
    // 被 ExecuteIndirect 讀取過的參數資源；診斷時記錄寫入它們的清除／複製／立即寫入命令（每種命令與資源限幾次）。
    static const auto watched_arguments=[]()->std::set<std::uint64_t>&{static std::set<std::uint64_t> watched;return watched;};
    static std::map<std::pair<std::string,std::uint64_t>,unsigned> watch_counts;
    const auto watch=[&](std::string_view op,std::uint64_t resource)->bool{
        if(!trace_d3d12 || !watched_arguments().contains(resource))return false;return ++watch_counts[{std::string(op),resource}]<=6;};
    const auto trace=[&](const char* format,auto... values){if(trace_d3d12 && trace_lines.fetch_add(1,std::memory_order_relaxed)<4000)std::fprintf(stderr,format,values...);};
    std::vector<GuestCallback> private_callbacks;
    const auto finish=[&](std::uint64_t value){
        if(trace_graphics_errors && value<=UINT32_MAX && (value&0x80000000U))std::fprintf(stderr,"[d3d12] %.*s HRESULT=%08x\n",static_cast<int>(symbol.size()),symbol.data(),static_cast<unsigned>(value));
        if(!private_callbacks.empty()){
            if(!call || d3d12_worker_context() || d3d12_local_call_flag())
                throw std::logic_error("D3D12 私有介面回呼必須由完整服務啟動");
            start_callbacks(state,memory,std::move(private_callbacks),Continuation::Return,value);
            return std::optional<std::uint32_t>{};
        }
        if(call)call->return_to(state,value);return std::optional<std::uint32_t>{};};
    if(x86_)return finish(service.family=="d3d12.dll"?unsupported:not_implemented);
    if(!d3d12_)d3d12_=std::make_shared<D3D12State>();
    auto& bridge=*d3d12_;
    const auto u32=[&](unsigned index){return static_cast<std::uint32_t>(arg(index));};
    // 提交執行緒的客體記憶體存取改經受保護的 MMU 視窗（見 D3D12GuestAccess）；客體執行緒照舊。
    const D3D12GuestAccess guest{memory,submit_job!=nullptr};
    const auto load=[&](std::uint64_t at,unsigned bits){return guest.load(GuestAddress{at},static_cast<std::uint8_t>(bits));};
    const auto store=[&](std::uint64_t at,unsigned bits,std::uint64_t value){guest.store(GuestAddress{at},static_cast<std::uint8_t>(bits),value);};
    const auto bytes=[&](std::uint64_t at,std::size_t size){std::vector<std::uint8_t> out(size);if(size)guest.read(GuestAddress{at},out);return out;};
    // 停駐呼叫執行緒直到內部事件設定：沿用一般物件等待與內部 handle 回收，不阻塞協調者或其他 vCPU。
    const auto park_on_event=[&](std::uint64_t handle){
        threads_.retained_wait_handles.push_back(handle);
        auto& thread=threads_.items.at(threads_.current);thread.wait={};thread.wait.kind=ThreadWaitKind::Objects;
        thread.wait.handles={handle};thread.wait.deadline=UINT64_MAX;thread.wait.order=++object_wait_order_;thread.status=ThreadStatus::Waiting;
        if(graphics_guard.owns_lock())graphics_guard.unlock();
        schedule(state,memory);
    };
    const auto note=[&](std::string text){if(d3d12_worker_context()){const std::lock_guard lock(bridge.notes_mutex);bridge.worker_notes.push_back(std::move(text));}else runtime_.module_events.push_back(std::move(text));};
    if(!d3d12_worker_context()){const std::lock_guard lock(bridge.notes_mutex);runtime_.module_events.merge(bridge.worker_notes);bridge.worker_notes.clear();}
    const auto report=[&](std::string_view name){if([&]{const std::lock_guard lock(bridge.notes_mutex);return bridge.reported.insert(std::string(name)).second;}()){note("d3d12_note=尚未支援 "+std::string(name));trace("[d3d12] 尚未支援 %.*s\n",static_cast<int>(name.size()),name.data());}};
    const auto interface_table=[&](Kind kind)->std::uint64_t{
        auto& table=bridge.tables[kind];
        if(!table){
            std::vector<std::uint64_t> entries;std::uint64_t release_service=0;
            if(kind==Kind::SwapChain){
                entries.reserve(std::size(swap_methods));
                for(const auto& [name,count]:swap_methods){(void)count;entries.push_back(resolve("internal-d3d12","Swap."+std::string(name)).value);}
            }else if(kind==Kind::Blob){
                for(const auto* name:{"Blob.QueryInterface","Blob.AddRef","Blob.Release","Blob.GetBufferPointer","Blob.GetBufferSize"})entries.push_back(resolve("internal-d3d12",name).value);
            }else{
                const auto* item=info_of(kind);const auto* abi=d3d12abi::find_interface(item->top);entries.reserve(abi->methods.size());
                // ID3D12Resource::GetGPUVirtualAddress 改由客體常式直接讀 [this+8]（建立時寫入的緩衝 GPU 位址），不經服務：
                // 電馭判客每幀上萬次，原本每次離開原生碼往返 worker 服務。X64ARM_GUEST_D3D12_GPUVA=0 關閉（含下方堆積起點）。
                static const bool guest_gpuva=[] {const auto* value=std::getenv("X64ARM_GUEST_D3D12_GPUVA");return !value || std::string_view(value)!="0";}();
                static const bool root_recording=[] {const auto* value=std::getenv("X64ARM_RESIDENT_D3D12_ROOT_BINDINGS");return !value || std::string_view(value)!="0";}();
                // 繪製（DrawInstanced／DrawIndexedInstanced）與輸入（IASetVertexBuffers／IASetIndexBuffer）常駐錄製：
                // 2026-11-14 電馭判客中畫質 720p 2 vCPU 開／關 45.21、44.29 對 43.99、43.67（另三輪關閉 42.7～43.2），
                // 最低完整秒 35／33 對 29／31；《暗影》4 vCPU 末段 43.6→45.0。預設開啟，=0 關閉。
                static const bool draw_recording=[] {const auto* value=std::getenv("X64ARM_RESIDENT_D3D12_DRAW_RECORDING");return !value || std::string_view(value)!="0";}();
                static const bool input_recording=[] {const auto* value=std::getenv("X64ARM_RESIDENT_D3D12_INPUT_RECORDING");return !value || std::string_view(value)!="0";}();
                // 清單狀態（管線、根簽章、根常數、拓撲、模板參考、單一視埠與剪裁矩形）、Dispatch 與除錯事件。
                static const bool state_recording=[] {const auto* value=std::getenv("X64ARM_RESIDENT_D3D12_STATE_RECORDING");return !value || std::string_view(value)!="0";}();
                // 描述元堆積的 CPU／GPU 起點同樣由客體常式讀 [this+8]／[this+16]（見 CreateDescriptorHeap）。
                // AddRef 與非最後一次 Release、Resource.GetDesc 同樣由客體常式直接讀寫物件欄位：D3D12 程式每幀的參照增減次數很高，
                // 不必每次離開原生碼。X64ARM_GUEST_D3D12_REFCOUNT=0／X64ARM_GUEST_D3D12_RESOURCE_DESC=0 各自恢復服務（對照用）。
                static const bool guest_refcount=[] {const auto* value=std::getenv("X64ARM_GUEST_D3D12_REFCOUNT");return !value || std::string_view(value)!="0";}();
                static const bool guest_description=[] {const auto* value=std::getenv("X64ARM_GUEST_D3D12_RESOURCE_DESC");return !value || std::string_view(value)!="0";}();
                // 兩個常式須同時存在；Release 在最後一次時尾跳虛擬表前一格保存的服務。
                const auto add_ref=guest_refcount?guest_thread_routine("D3D12ObjectAddRef").value:0,release_ref=guest_refcount?guest_thread_routine("D3D12ObjectRelease").value:0;
                const auto routine=[&](std::string_view method)->std::uint64_t{
                    if(add_ref && release_ref && method=="AddRef")return add_ref;
                    if(add_ref && release_ref && method=="Release")return release_ref;
                    if(guest_description && kind==Kind::Resource && method=="GetDesc")return guest_thread_routine("D3D12ResourceGetDesc").value;
                    if(kind==Kind::List &&
                       ((root_recording && std::ranges::find(d3d12_root_binding_names,method)!=d3d12_root_binding_names.end()) ||
                        (draw_recording && std::ranges::find(d3d12_draw_names,method)!=d3d12_draw_names.end()) ||
                        (input_recording && std::ranges::find(d3d12_input_names,method)!=d3d12_input_names.end()) ||
                        (state_recording && std::ranges::find(d3d12_state_records,method,&D3D12StateRecord::name)!=d3d12_state_records.end()))){
                        const auto address=guest_thread_routine("D3D12List"+std::string(method)).value;
                        bridge.guest_root_recording|=address!=0;
                        return address;
                    }
                    // 除錯事件只供逐 pass 診斷使用，未開啟時客體直接返回。
                    if(kind==Kind::List && state_recording && !d3d12_pass_stats().dir &&
                       (method=="BeginEvent" || method=="EndEvent" || method=="SetMarker"))return guest_thread_routine("D3D12ListEvent").value;
                    if(!guest_gpuva)return 0;
                    if(kind==Kind::Resource && method=="GetGPUVirtualAddress")return guest_thread_routine("D3D12ResourceGetGPUVirtualAddress").value;
                    if(kind==Kind::DescriptorHeap && method=="GetCPUDescriptorHandleForHeapStart")return guest_thread_routine("D3D12HeapGetCPUDescriptorHandleForHeapStart").value;
                    if(kind==Kind::DescriptorHeap && method=="GetGPUDescriptorHandleForHeapStart")return guest_thread_routine("D3D12HeapGetGPUDescriptorHandleForHeapStart").value;
                    if(kind==Kind::Device && detail::d3d12_descriptor_lowering_enabled() &&
                       (method=="CreateConstantBufferView" || method=="CopyDescriptorsSimple"))
                        return guest_thread_routine("D3D12Device"+std::string(method)).value;
                    return 0;
                };
                release_service=resolve("internal-d3d12",std::string(item->prefix)+"Release").value;
                for(std::size_t i=0;i<abi->methods.size();++i){
                    const auto guest=routine(abi->methods[i].name);
                    entries.push_back(guest?guest:resolve("internal-d3d12",std::string(item->prefix)+std::string(abi->methods[i].name)).value);
                }
            }
            const auto provider=kind==Kind::SwapChain?u"dxgi.dll":u"d3d12.dll";std::vector<std::uint64_t> created;
            const auto module=load_module(memory,provider,0,created,{},&state);
            // 交換鏈、佇列與裝置的方法由所屬 DLL 提供入口，供覆蓋層一類的函式攔截使用；命令清單等高頻介面維持原入口。
            if(kind==Kind::SwapChain)publish_method_entries(state,memory,"dxgi.dll",entries);
            else if(kind==Kind::Queue || kind==Kind::Device)publish_method_entries(state,memory,"d3d12.dll",entries);
            entries.insert(entries.begin(),release_service); // 虛擬表前一格：客體 Release 常式的最後一次釋放入口。
            std::vector<std::uint8_t> data(entries.size()*8);
            for(std::size_t i=0;i<entries.size();++i)for(unsigned n=0;n<8;++n)data[i*8+n]=static_cast<std::uint8_t>(entries[i]>>(n*8));
            table=detail::initialize_builtin_module_data(memory,runtime_.builtin_images.at(module),data)+8;
        }
        return table;
    };
    const auto create=[&](Kind kind,std::uint64_t device)->std::uint64_t{
        const auto table=interface_table(kind);
        // [0] vtable、[8] 依種類保存客體常式讀取的值（Blob 資料、資源 GPU 位址、堆積 CPU 起點），堆積另有 [16] GPU 起點。
        // 欄位配置見 d3d12_object_layout.h。
        if(graphics_local())throw HostCallFault("worker 不可建立 D3D12 物件");
        if(bridge.next_header==bridge.header_end){
            constexpr std::uint64_t batch=128*X64ARM_D3D12_OBJECT_SIZE;
            auto base=allocate_heap(memory,batch);
            auto bytes=batch;
            if(!base){bytes=X64ARM_D3D12_OBJECT_SIZE;base=allocate_heap(memory,bytes);}
            if(!base)throw std::bad_alloc();
            bridge.next_header=base;bridge.header_end=base+bytes;
        }
        const auto pointer=bridge.next_header;
        bridge.next_header+=X64ARM_D3D12_OBJECT_SIZE;
        store(pointer,64,table);store(pointer+8,64,0);store(pointer+16,64,0);store(pointer+X64ARM_D3D12_OBJECT_REFERENCES,64,1);
        D3D12State::Object object;object.kind=kind;object.device=device;bridge.objects.emplace(pointer,std::move(object));
        if(device && bridge.objects.contains(device))(void)d3d12_adjust_references(memory,device,true);
        return pointer;
    };
    // GetDesc 的客體常式仍從物件 +16 讀取獨立的 56 位元組。每批用一筆客體配置，
    // 空槽以位元記錄，整批空出時最多保留一批給反覆建立／釋放。客體可見的物件表頭本身不重用。
    const auto publish_description=[&](std::uint64_t object,D3D12State::Resource& r){
        auto& blocks=bridge.descriptions;
        if(blocks.empty() || !blocks.front().free){
            constexpr unsigned slots=32;
            blocks.emplace_front();
            auto& block=blocks.front();
            block.base=std::exchange(bridge.spare_description_base,0);
            if(!block.base)block.base=allocate_heap(memory,slots*r.desc.size());
            block.all_slots=UINT32_MAX;
            if(!block.base){
                block.base=allocate_heap(memory,r.desc.size());
                block.all_slots=1;
                if(!block.base){blocks.pop_front();return;} // 仍可經宿主 GetDesc 取回描述。
            }
            block.free=block.all_slots;
        }
        auto it=blocks.begin();
        const auto slot=static_cast<unsigned>(std::countr_zero(it->free));
        const auto copy=it->base+slot*r.desc.size();
        memory.write(GuestAddress{copy},r.desc);
        store(object+X64ARM_D3D12_RESOURCE_DESC_POINTER,64,copy);
        r.description_block=it;r.description_bit=1U<<slot;
        it->free&=~r.description_bit;
        if(!it->free)blocks.splice(blocks.end(),blocks,it);
    };
    const auto retire_description=[&](std::uint64_t object,const D3D12State::Resource& r){
        if(!r.description_bit)return;
        // 先撤銷客體指標。歸還位置只信任宿主記錄，避免由客體欄位決定要釋放的配置。
        store(object+X64ARM_D3D12_RESOURCE_DESC_POINTER,64,0);
        auto& blocks=bridge.descriptions;
        const auto it=r.description_block;
        const bool was_full=!it->free;
        it->free|=r.description_bit;
        if(it->free==it->all_slots){
            if(!bridge.spare_description_base && it->all_slots==UINT32_MAX)bridge.spare_description_base=it->base;
            else (void)free_heap(memory,it->base,state);
            blocks.erase(it);
        }else if(was_full)blocks.splice(blocks.begin(),blocks,it);
    };
    const auto blob=[&](std::vector<std::uint8_t> data){const auto object=create(Kind::Blob,0);const auto copy=allocate_heap(memory,std::max<std::size_t>(data.size(),1));if(!copy)throw std::bad_alloc();
        if(!data.empty())memory.write(GuestAddress{copy},data);store(object+8,64,copy);bridge.blobs[object]=std::move(data);return object;};
    // QueryInterface 取得物件：IID 屬於該種類介面鏈才成功。
    const auto query=[&](std::uint64_t self,std::uint64_t riid,std::uint64_t out)->std::uint32_t{
        if(!out)return pointer_error;store(out,64,0);if(!riid)return invalid;
        const auto found=bridge.objects.find(self);if(found==bridge.objects.end())return invalid;
        const auto iid=read_guid(memory,riid);bool match=iid==iid_unknown || (found->second.kind==Kind::Blob && iid==iid_blob) ||
            (found->second.kind==Kind::SwapChain && std::find(swap_iids.begin(),swap_iids.end(),iid)!=swap_iids.end());
        if(const auto* item=info_of(found->second.kind))for(const auto name:item->chain)if(const auto* abi=d3d12abi::find_interface(name);abi && abi->iid==iid)match=true;
        if(!match){
            if(trace_graphics_errors){std::array<std::uint8_t,16> raw{};memory.read(GuestAddress{riid},raw);std::fprintf(stderr,"[d3d12] QueryInterface kind=%u iid=",static_cast<unsigned>(found->second.kind));for(const auto b:raw)std::fprintf(stderr,"%02x",b);std::fprintf(stderr,"\n");}
            return no_interface;
        }
        if(!d3d12_adjust_references(memory,self,true))return invalid;
        store(out,64,self);return ok;
    };
    const auto give=[&](std::uint64_t object,std::uint64_t riid,std::uint64_t out)->std::uint32_t{
        // 新物件參照由呼叫端取得；介面不符時釋放剛建立的物件。
        const auto result=query(object,riid,out);
        (void)d3d12_adjust_references(memory,object,false);return result;
    };
    // D3D12CreateDevice：功能層級最高 12_1；Metal 後端由 D3D11 相同工廠建立。
    if(symbol=="D3D12CreateDevice"){
        // 1_0_GENERIC（0x100）／1_0_CORE（0x1000）為計算專用層級，完整裝置亦滿足。
        const auto level=u32(1);
        const std::uint32_t max_level=d3d12_maximum_feature_level();
        if(level!=0x100 && level!=0x1000 && (level<0xb000 || level>max_level)){
            if(std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS"))std::fprintf(stderr,"[d3d12] D3D12CreateDevice 要求的最低特性等級 0x%x 超出支援\n",level);
            return finish(level>max_level?unsupported:invalid);
        }
        if(arg(0) && !arg(3))return finish(false_ok);
        std::shared_ptr<NativeOpenGlContext> native;
        try{native=make_metal_opengl(nullptr,1,1);}catch(const std::exception&){native.reset();}
        if(!native)return finish(unsupported);
        if(!arg(3))return finish(false_ok);
        // 模組內唯讀表只在裝置建立的協調者階段初始化；後續並行資源建立共用已發布的表。
        for(const auto& item:kinds())(void)interface_table(item.kind);
        (void)interface_table(Kind::SwapChain);(void)interface_table(Kind::Blob);
        // 每幀十餘次 ExecuteCommandLists：在途上限 3 讓 CPU 每三次提交就等 GPU（電馭判客 Benchmark 上限 8 時快約 8%）。
        native->graphics_submission_depth(8);
        if(d3d12_async_submit_enabled())d3d12_start_submitter(memory);
        std::shared_ptr<D3D12DrawPool> pool;
        // 只在有提交執行緒時啟用：重播都在提交執行緒上，其他執行緒的後端呼叫持圖形鎖並先等佇列清空。
        static const bool command_thread=[] {const auto* value=std::getenv("X64ARM_D3D12_COMMAND_THREAD");return !value || std::string_view(value)!="0";}();
        if(command_thread && d3d12_submitter_){
            // 編碼執行緒的錯誤記成 D3D12 註記（與重播失敗相同），不延到協調者或其他執行緒的後端呼叫才拋出。
            auto* const shared=d3d12_.get();
            native=make_metal_command_thread(std::move(native),[shared,traced=std::make_shared<DiagnosticEvents>()](const std::string& error){
                static const bool trace_errors=std::getenv("X64ARM_TRACE_D3D12")!=nullptr || std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS")!=nullptr;
                const std::lock_guard lock(shared->notes_mutex);
                shared->worker_notes.push_back("d3d12_note=編碼執行緒失敗："+error);
                if(trace_errors && traced->push_back(error))std::fprintf(stderr,"[d3d12] 編碼執行緒失敗：%s\n",error.c_str());
            });
            pool=std::make_shared<D3D12DrawPool>();
        }
        // 裝置一經發布就不再更改。特性查詢、建立管線、錄製和提交共用同一個判定。
        auto mesh_support=native->graphics_mesh_support();
        if(const auto* value=std::getenv("X64ARM_D3D12_MESH");value && std::string_view(value)=="0")
            mesh_support=NativeGraphics::MeshSupport::None;
        const auto device=create(Kind::Device,0);bridge.devices[device]=D3D12State::Device{std::move(native),0xc100,std::move(pool),mesh_support,{}};
        return finish(give(device,arg(2),arg(3)));
    }
    if(symbol=="D3D12GetDebugInterface" || symbol=="D3D12GetInterface" || symbol=="D3D12EnableExperimentalFeatures"){
        if(symbol!="D3D12EnableExperimentalFeatures" && arg(symbol=="D3D12GetInterface"?2:1))store(arg(symbol=="D3D12GetInterface"?2:1),64,0);
        return finish(no_interface);
    }
    // 根簽章：客體 D3D12 描述轉成 vkd3d 1.1 描述後序列化為 DXBC RTS0。
    if(symbol=="D3D12SerializeRootSignature" || symbol=="D3D12SerializeVersionedRootSignature"){
        const bool versioned=symbol=="D3D12SerializeVersionedRootSignature";const auto out=arg(versioned?1:2),error_out=arg(versioned?2:3);
        if(!out)return finish(pointer_error);store(out,64,0);if(error_out)store(error_out,64,0);
        if(!arg(0))return finish(invalid);
        std::uint32_t version=versioned?static_cast<std::uint32_t>(load(arg(0),32)):u32(1);const auto desc=versioned?arg(0)+8:arg(0);
        if(version!=1 && version!=2)return finish(invalid);
        const bool v11=version==2;
        vkd3d_shader_versioned_root_signature_desc root{};root.version=VKD3D_SHADER_ROOT_SIGNATURE_VERSION_1_1;
        std::vector<vkd3d_shader_root_parameter1> parameters(static_cast<std::size_t>(load(desc,32)));
        std::vector<std::vector<vkd3d_shader_descriptor_range1>> ranges(parameters.size());
        std::vector<vkd3d_shader_static_sampler_desc> samplers(static_cast<std::size_t>(load(desc+16,32)));
        if(parameters.size()>64 || samplers.size()>2032)return finish(invalid);
        const auto parameter_at=load(desc+8,64),sampler_at=load(desc+24,64);
        for(std::size_t i=0;i<parameters.size();++i){
            const auto at=parameter_at+i*32;auto& p=parameters[i];p.parameter_type=static_cast<vkd3d_shader_root_parameter_type>(load(at,32));p.shader_visibility=static_cast<vkd3d_shader_visibility>(load(at+24,32));
            if(p.parameter_type==VKD3D_SHADER_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE){
                const auto count=load(at+8,32),list=load(at+16,64);if(count>4096)return finish(invalid);
                for(std::uint64_t j=0;j<count;++j){const auto r=list+j*(v11?24:20);vkd3d_shader_descriptor_range1 range{};
                    range.range_type=static_cast<vkd3d_shader_descriptor_type>(load(r,32));range.descriptor_count=static_cast<unsigned>(load(r+4,32));range.base_shader_register=static_cast<unsigned>(load(r+8,32));
                    range.register_space=static_cast<unsigned>(load(r+12,32));range.flags=v11?static_cast<vkd3d_shader_descriptor_range_flags>(load(r+16,32)):VKD3D_SHADER_DESCRIPTOR_RANGE_FLAG_NONE;
                    range.descriptor_table_offset=static_cast<unsigned>(load(r+(v11?20:16),32));ranges[i].push_back(range);}
                p.u.descriptor_table.descriptor_range_count=static_cast<unsigned>(ranges[i].size());p.u.descriptor_table.descriptor_ranges=ranges[i].data();
            }else if(p.parameter_type==VKD3D_SHADER_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS){
                p.u.constants.shader_register=static_cast<unsigned>(load(at+8,32));p.u.constants.register_space=static_cast<unsigned>(load(at+12,32));p.u.constants.value_count=static_cast<unsigned>(load(at+16,32));
            }else{
                p.u.descriptor.shader_register=static_cast<unsigned>(load(at+8,32));p.u.descriptor.register_space=static_cast<unsigned>(load(at+12,32));
                p.u.descriptor.flags=v11?static_cast<vkd3d_shader_root_descriptor_flags>(load(at+16,32)):VKD3D_SHADER_ROOT_DESCRIPTOR_FLAG_NONE;
            }
        }
        for(std::size_t i=0;i<samplers.size();++i){
            const auto at=sampler_at+i*52;auto& s=samplers[i];
            s.filter=static_cast<vkd3d_shader_filter>(load(at,32));s.address_u=static_cast<vkd3d_shader_texture_address_mode>(load(at+4,32));
            s.address_v=static_cast<vkd3d_shader_texture_address_mode>(load(at+8,32));s.address_w=static_cast<vkd3d_shader_texture_address_mode>(load(at+12,32));
            s.mip_lod_bias=std::bit_cast<float>(static_cast<std::uint32_t>(load(at+16,32)));s.max_anisotropy=static_cast<unsigned>(load(at+20,32));
            s.comparison_func=static_cast<vkd3d_shader_comparison_func>(load(at+24,32));s.border_colour=static_cast<vkd3d_shader_static_border_colour>(load(at+28,32));
            s.min_lod=std::bit_cast<float>(static_cast<std::uint32_t>(load(at+32,32)));s.max_lod=std::bit_cast<float>(static_cast<std::uint32_t>(load(at+36,32)));
            s.shader_register=static_cast<unsigned>(load(at+40,32));s.register_space=static_cast<unsigned>(load(at+44,32));s.shader_visibility=static_cast<vkd3d_shader_visibility>(load(at+48,32));
        }
        root.u.v_1_1.parameter_count=static_cast<unsigned>(parameters.size());root.u.v_1_1.parameters=parameters.data();
        root.u.v_1_1.static_sampler_count=static_cast<unsigned>(samplers.size());root.u.v_1_1.static_samplers=samplers.data();
        root.u.v_1_1.flags=static_cast<vkd3d_shader_root_signature_flags>(load(desc+32,32));
        vkd3d_shader_versioned_root_signature_desc converted{};const vkd3d_shader_versioned_root_signature_desc* serialized=&root;
        if(!v11){if(vkd3d_shader_convert_root_signature(&converted,VKD3D_SHADER_ROOT_SIGNATURE_VERSION_1_0,&root)<0)return finish(invalid);serialized=&converted;}
        vkd3d_shader_code code{};char* messages=nullptr;const auto status=vkd3d_shader_serialize_root_signature(serialized,&code,&messages);
        if(!v11)vkd3d_shader_free_root_signature(&converted);
        if(status<0){if(error_out){const std::string text=messages?messages:"";store(error_out,64,blob(std::vector<std::uint8_t>(text.begin(),text.end()+0)));}vkd3d_shader_free_messages(messages);return finish(invalid);}
        vkd3d_shader_free_messages(messages);
        std::vector<std::uint8_t> data(static_cast<const std::uint8_t*>(code.code),static_cast<const std::uint8_t*>(code.code)+code.size);vkd3d_shader_free_shader_code(&code);
        store(out,64,blob(std::move(data)));return finish(ok);
    }
    // 零複製映射撤除客體範圍；宿主記憶體由 GPU 別名持有到在途命令完成。
    const auto unmap=[&](std::uint64_t address,std::uint64_t size){try{memory.unmap(GuestAddress{address},static_cast<std::size_t>(size));}catch(const std::exception&){}};
    const auto retire_resource=[&](std::uint64_t object){
        const auto r=bridge.resources.find(object);if(r==bridge.resources.end())return;
        retire_description(object,r->second);
        if(r->second.address)if(const auto a=bridge.addresses.find(r->second.address);a!=bridge.addresses.end() && a->second==object)bridge.addresses.erase(a);
        if(r->second.host_mapping)unmap(r->second.cpu,r->second.host_mapping);
        else if(r->second.cpu && r->second.owned_cpu)(void)free_heap(memory,r->second.cpu,state);
        bridge.forget_address_hits(r->second);bridge.cpu_tiled.erase(object);bridge.resources.erase(r);
    };
    // 沿用客體 IUnknown 的 ABI。先排入新參照再歸還舊參照，客體回呼於離開圖形鎖後執行。
    const auto private_ref=[&](std::uint64_t pointer,unsigned slot){
        if(!pointer)return;
        const auto table=load(pointer,64);
        private_callbacks.push_back({load(table+slot*8,64),{pointer}});
    };
    const auto retire_private=[&](const D3D12State::Object& object){
        for(const auto& item:object.data)private_ref(item.second.interface_pointer,2);
    };
    const auto retire_device=[&](std::uint64_t owner){
        bridge.devices.erase(owner);
        if(bridge.spare_description_base)(void)free_heap(memory,std::exchange(bridge.spare_description_base,0),state);
    };
    const auto release_owner=[&](std::uint64_t owner){
        if(!owner)return;
        const auto parent=bridge.objects.find(owner);
        if(parent==bridge.objects.end())return;
        // 裝置可能只剩子物件持有。透過正常 Release 處理其私有介面與最後一次釋放。
        if(parent->second.has_interfaces())private_ref(owner,2);
        else if(d3d12_adjust_references(memory,owner,false).value_or(1)==0 && parent->second.kind==Kind::Device){
            retire_device(owner);
            bridge.objects.erase(parent);
        }
    };
    const auto refresh_rate=[&](D3D12State::SwapChain& swap){
        if(native_gui_)if(const auto mode=native_gui_->current_display_mode();mode && mode->refresh_numerator && mode->refresh_denominator){
            swap.refresh_numerator=static_cast<std::uint32_t>(mode->refresh_numerator);swap.refresh_denominator=static_cast<std::uint32_t>(mode->refresh_denominator);}
    };
    // 交換鏈只持有每個緩衝的一份參照。外部仍持有的資源循一般 Release 路徑完成回收。
    const auto release_swap_buffers=[&](const std::vector<std::uint64_t>& buffers){
        for(const auto buffer:buffers){
            const auto entry=bridge.objects.find(buffer);
            if(entry==bridge.objects.end() || d3d12_adjust_references(memory,buffer,false).value_or(1)!=0)continue;
            const auto device=entry->second.device;
            retire_private(entry->second);retire_resource(buffer);bridge.objects.erase(entry);
            release_owner(device);
        }
    };
    // 先完成整組資源與原生表面，失敗時保留原有的尺寸、格式、緩衝和目前索引。
    const auto swap_buffers=[&](D3D12State::SwapChain& swap,std::uint32_t count,std::uint32_t width,std::uint32_t height,std::uint32_t format){
        auto& native=*bridge.devices.at(swap.device).native;
        std::vector<std::uint64_t> next;next.reserve(count);
        // DXGI_SWAP_CHAIN_DESC1.BufferUsage（位移 24）含 DXGI_USAGE_UNORDERED_ACCESS（0x400）時，後方緩衝允許 UAV：
        // 資源旗標加 D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS，原生紋理也要可供著色器寫入（運算著色器直接寫入後方緩衝的最後合成）。
        std::uint32_t usage=0;if(swap.desc1.size()>=28)std::memcpy(&usage,swap.desc1.data()+24,4);
        const bool unordered=(usage&0x400U)!=0;
        try{
            for(std::uint32_t i=0;i<count;++i){
                D3D12State::Resource r;r.dimension=3;r.width=width;r.height=height;r.format=format;r.flags=unordered?5U:1U;r.heap_type=1;
                const auto put=[&](unsigned at,std::uint64_t value,unsigned size){std::memcpy(r.desc.data()+at,&value,size);};
                put(0,3,4);put(16,width,8);put(24,height,4);put(28,1|(1U<<16),4);put(32,format,4);put(36,1,4);put(48,r.flags,4);
                GraphicsResourceDesc d;d.dimension=3;d.width=width;d.height=height;d.format=format;d.bind=unordered?0xa8U:0x28U;r.gpu=native.graphics_resource(d);
                const auto object=create(Kind::Resource,swap.device);next.push_back(object);
                publish_description(object,r);bridge.resources[object]=std::move(r);
            }
            if(gui_.windows.contains(swap.window))swap.native->drawable(native_gui_?claim_graphics_view(swap.window):nullptr,width,height);
        }catch(...){
            release_swap_buffers(next);throw;
        }
        swap.buffers.swap(next);swap.index=0;
        swap.width=swap.source_width=width;swap.height=swap.source_height=height;swap.format=format;
        std::memcpy(swap.desc1.data()+28,&count,4);
        release_swap_buffers(next);
    };
    // DXGI 工廠收到 D3D12 佇列時轉入此處；參數位置與原 API 相同（D3D12 只允許翻轉模型）。
    if(symbol=="DXGI.CreateSwapChain" || symbol=="DXGI.CreateSwapChainForHwnd"){
        const bool modern=symbol=="DXGI.CreateSwapChainForHwnd";const auto queue=arg(1),out=arg(modern?6:3),desc=arg(modern?3:2);
        if(!out || !desc)return finish(pointer_error);store(out,64,0);
        if(!bridge.queues.contains(queue))return finish(invalid);
        D3D12State::SwapChain swap;std::uint32_t count=0,effect=0,samples=0;
        if(modern){swap.window=arg(2);swap.width=static_cast<std::uint32_t>(load(desc,32));swap.height=static_cast<std::uint32_t>(load(desc+4,32));swap.format=static_cast<std::uint32_t>(load(desc+8,32));
            samples=static_cast<std::uint32_t>(load(desc+16,32));count=static_cast<std::uint32_t>(load(desc+28,32));effect=static_cast<std::uint32_t>(load(desc+36,32));swap.flags=static_cast<std::uint32_t>(load(desc+44,32));swap.desc1=bytes(desc,48);
            // pFullscreenDesc 為 NULL 表示視窗模式。
            if(arg(4)){const auto full=bytes(arg(4),20);std::copy(full.begin(),full.end(),swap.fullscreen.begin());}else swap.fullscreen[16]=1;}
        else{swap.width=static_cast<std::uint32_t>(load(desc,32));swap.height=static_cast<std::uint32_t>(load(desc+4,32));swap.format=static_cast<std::uint32_t>(load(desc+16,32));
            samples=static_cast<std::uint32_t>(load(desc+28,32));count=static_cast<std::uint32_t>(load(desc+40,32));swap.window=load(desc+48,64);effect=static_cast<std::uint32_t>(load(desc+60,32));swap.flags=static_cast<std::uint32_t>(load(desc+64,32));
            swap.desc1.assign(48,0);const auto put=[&](unsigned at,std::uint32_t value){std::memcpy(swap.desc1.data()+at,&value,4);};
            put(8,swap.format);put(16,samples);put(24,static_cast<std::uint32_t>(load(desc+36,32)));put(28,count);put(36,effect);put(44,swap.flags);
            // DXGI_SWAP_CHAIN_DESC 的 RefreshRate、ScanlineOrdering、Scaling 與 Windowed 對應全螢幕描述。
            const auto full=bytes(desc+8,8);std::copy(full.begin(),full.end(),swap.fullscreen.begin());
            const auto put_full=[&](unsigned at,std::uint32_t value){std::memcpy(swap.fullscreen.data()+at,&value,4);};
            put_full(8,static_cast<std::uint32_t>(load(desc+20,32)));put_full(12,static_cast<std::uint32_t>(load(desc+24,32)));put_full(16,load(desc+56,32)?1:0);}
        const auto window=gui_.windows.find(swap.window);if(window==gui_.windows.end())return finish(invalid);
        if(!swap.width)swap.width=window->second.width;if(!swap.height)swap.height=window->second.height;
        if((effect!=3 && effect!=4) || count<2 || count>16 || samples!=1 || !swap.width || !swap.height)return finish(invalid);
        swap.queue=queue;swap.device=bridge.objects.at(queue).device;swap.factory=arg(0);
        try{swap.native=make_metal_opengl(nullptr,1,1);swap_buffers(swap,count,swap.width,swap.height,swap.format);}
        catch(const std::exception& error){runtime_.module_events.push_back(std::string("d3d12_note=CreateSwapChain 失敗：")+error.what());return finish(invalid);}
        refresh_rate(swap);
        const auto object=create(Kind::SwapChain,swap.device);bridge.swaps[object]=std::move(swap);store(out,64,object);return finish(ok);
    }
    if(symbol=="D3D12CreateRootSignatureDeserializer" || symbol=="D3D12CreateVersionedRootSignatureDeserializer"){if(arg(3))store(arg(3),64,0);report(symbol);return finish(not_implemented);}
    const auto dot=symbol.find('.');if(dot==std::string_view::npos)return finish(not_implemented);
    const auto member=symbol.substr(dot+1);const auto self=arg(0);
    const auto found=bridge.objects.find(self);if(found==bridge.objects.end())return finish(invalid);
    const auto kind=found->second.kind;
    // 已關閉的共用控制代碼持有的參照：由完整的裝置呼叫走客體 Release 歸還（見 D3D12State::Share）。
    if(kind==Kind::Device && call && bridge.share_releases->pending.load(std::memory_order_acquire) && !d3d12_worker_context() && !d3d12_local_call_flag()){
        const std::lock_guard lock(bridge.share_releases->mutex);bridge.share_releases->pending.store(false,std::memory_order_relaxed);
        for(const auto object:std::exchange(bridge.share_releases->objects,{}))if(bridge.objects.contains(object))private_ref(object,2);
    }
    if(member=="QueryInterface")return finish(query(self,arg(1),arg(2)));
    if(member=="AddRef")return finish(d3d12_adjust_references(memory,self,true).value_or(UINT32_MAX));
    if(member=="Release"){
        // 物件與宿主資源在最後一個參照釋放時移除；客體記憶體區塊保留，避免懸置的 vtable 指標。
        const auto remaining=d3d12_adjust_references(memory,self,false).value_or(0);
        if(!remaining){
            const auto device=found->second.device;
            if(!bridge.shareable.empty())bridge.shareable.erase(self);
            retire_private(found->second);
            if(trace_resource_lifetime && kind==Kind::Resource){std::uint64_t caller=0;try{caller=load(state.reg(Gpr::Rsp),64);}catch(const MemoryFault&){}
                std::fprintf(stderr,"[d3d12_lifetime] free object=0x%llx caller=0x%llx\n",static_cast<unsigned long long>(self),static_cast<unsigned long long>(caller));}
            // 交換鏈：先銷毀 D3D11／DXGI 橋接層的顯示身分；仍在全螢幕時還原視窗（與 D3D11 交換鏈釋放相同），並釋放它持有的輸出、介面卡與工廠。
            if(kind==Kind::SwapChain && call)(void)invoke_d3d11_full(state,memory,WindowsServiceDescriptor{"internal-d3d12-swap","DisplayRelease",1});
            // 位址索引同時移除：資源與描述元堆積常逐幀建立／釋放，只在查詢時清除失效項目會讓索引無限增長、查找越來越慢。
            if(kind==Kind::Resource)retire_resource(self);
            if(kind==Kind::DescriptorHeap)if(const auto h=bridge.heaps.find(self);h!=bridge.heaps.end()){
                // 控制代碼不重用。撤銷數值槽後，懸空或超界控制代碼會交給宿主核對。
                if(h->second.cpu-descriptor_arena_handle<descriptor_arena_handles)
                    std::ranges::fill(h->second.descriptor_words,0);
                bridge.descriptor_epoch=D3D12State::next_descriptor_epoch();
                bridge.descriptor_ranges.erase(h->second.cpu);
                if(h->second.gpu)bridge.descriptor_ranges.erase(h->second.gpu);
            }
            if(kind==Kind::Device && bridge.descriptor_arena_address)store(self+X64ARM_D3D12_DESCRIPTOR_DEVICE_ARENA,64,0);
            if(kind==Kind::List)if(const auto l=bridge.lists.find(self);l!=bridge.lists.end()){
                if(const auto buffer=l->second.root_buffer){
                    store(self+X64ARM_D3D12_LIST_ROOT_BUFFER,64,0);
                    if(bridge.free_recording_count<bridge.free_recordings.size())
                        bridge.free_recordings[bridge.free_recording_count++]=buffer;
                    else (void)free_heap(memory,buffer,state);
                }
                bridge.lists.erase(l);
            }
            if(kind==Kind::Heap){if(const auto h=bridge.memory_heaps.find(self);h!=bridge.memory_heaps.end()){
                if(h->second.host)unmap(h->second.cpu,h->second.host_bytes.size());else if(h->second.cpu && !h->second.external)(void)free_heap(memory,h->second.cpu,state);bridge.memory_heaps.erase(h);}}
            if(kind==Kind::CommandSignature)bridge.signatures.erase(self);
            if(kind==Kind::QueryHeap)bridge.query_heaps.erase(self);
            if(kind==Kind::DescriptorHeap)bridge.heaps.erase(self);
            if(kind==Kind::RootSignature)bridge.roots.erase(self);
            if(kind==Kind::Pipeline)bridge.pipelines.erase(self);
            if(kind==Kind::Fence)bridge.fences.erase(self);
            if(kind==Kind::Queue){bridge.queues.erase(self);bridge.queue_priorities.erase(self);}
            if(kind==Kind::PipelineLibrary)if(const auto library=bridge.libraries.find(self);library!=bridge.libraries.end()){
                for(const auto& [name,pipeline]:library->second)if(const auto entry=bridge.objects.find(pipeline);pipeline && entry!=bridge.objects.end() && d3d12_adjust_references(memory,pipeline,false).value_or(1)==0){
                    const auto owner=entry->second.device;retire_private(entry->second);
                    bridge.pipelines.erase(pipeline);bridge.objects.erase(entry);release_owner(owner);}
                bridge.libraries.erase(library);
            }
            if(kind==Kind::SwapChain)if(const auto swap=bridge.swaps.find(self);swap!=bridge.swaps.end()){release_swap_buffers(swap->second.buffers);bridge.swaps.erase(swap);}
            if(kind==Kind::Blob){if(const auto data=load(self+8,64))(void)free_heap(memory,data,state);bridge.blobs.erase(self);}
            if(kind==Kind::Device)retire_device(self);
            bridge.objects.erase(found);
            release_owner(device);
        }
        return finish(remaining);
    }
    if(kind==Kind::Blob){
        if(member=="GetBufferPointer")return finish(load(self+8,64));
        if(member=="GetBufferSize"){const auto data=bridge.blobs.find(self);return finish(data==bridge.blobs.end()?0:data->second.size());}
        return finish(not_implemented);
    }
    // ID3D12Object 共用方法。名稱、一般資料與介面共用同一個 GUID 空間。
    if(member=="SetName" || member=="SetPrivateData" || member=="SetPrivateDataInterface" || member=="GetPrivateData"){
        constexpr std::array<std::uint8_t,16> debug_name_w{0xd8,0x5f,0xca,0x4c,0x1f,0x92,0xc8,0x42,0x85,0x66,0x70,0xca,0xf2,0xa9,0xb7,0x41};
        const bool name=member=="SetName";
        if(!name && !arg(1))return finish(invalid);
        const auto key=name?debug_name_w:read_guid(memory,arg(1));
        auto& data=found->second.data;
        const auto old=data.find(key);
        if(member=="GetPrivateData"){
            if(!arg(2))return finish(invalid);
            if(old==data.end()){store(arg(2),32,0);return finish(not_found);}
            const auto& entry=old->second;
            const auto capacity=load(arg(2),32);store(arg(2),32,entry.bytes.size());
            if(!arg(3))return finish(ok);
            if(capacity<entry.bytes.size())return finish(0x887a0003U);
            memory.write(GuestAddress{arg(3)},entry.bytes);
            private_ref(entry.interface_pointer,1);
            return finish(ok);
        }
        if((name && !arg(1)) || (member=="SetPrivateData" && !arg(3))){
            if(old==data.end())return finish(false_ok);
            private_ref(old->second.interface_pointer,2);
            data.erase(old);
            return finish(ok);
        }
        try{
            D3D12State::PrivateData next;
            if(name){
                const auto text=read_utf16(memory,GuestAddress{arg(1)},32768);
                next.bytes.resize((text.size()+1)*sizeof(char16_t));
                std::memcpy(next.bytes.data(),text.c_str(),next.bytes.size());
            }else if(member=="SetPrivateDataInterface"){
                // 空介面仍是一份可讀取的空指標，與刪除資料不同。
                next.interface_pointer=arg(2);
                next.bytes.resize(sizeof(next.interface_pointer));
                std::memcpy(next.bytes.data(),&next.interface_pointer,next.bytes.size());
                private_ref(next.interface_pointer,1);
            }else{
                if(u32(2))memory.check(GuestAddress{arg(3)},u32(2),Access::Read);
                next.bytes=bytes(arg(3),u32(2));
            }
            if(old!=data.end())private_ref(old->second.interface_pointer,2);
            data.insert_or_assign(key,std::move(next));
        }catch(const std::bad_alloc&){
            private_callbacks.clear();
            return finish(no_memory);
        }
        return finish(ok);
    }
    if(member=="GetDevice"){const auto device=kind==Kind::Device?self:found->second.device;return finish(query(device,arg(1),arg(2)));}
    // 目前物件已在上方查到：直接取所屬裝置，不再對物件表做第二次樹狀查找（每次服務呼叫都經過）。
    auto& device=bridge.devices.at(kind==Kind::Device?self:found->second.device);auto& native=*device.native;
    const auto heap_at=[&](std::uint64_t handle,bool gpu){return d3d12_heap_at(bridge,handle,gpu);};
    const auto write_descriptor=[&](std::uint64_t handle)->D3D12DescriptorWrite{
        const auto [heap,index]=heap_at(handle,false);
        return D3D12DescriptorWrite(bridge,heap,index);
    };
    // 錄製時解析的 RTV／DSV／UAV，與描述元複製共用同一版本及分段鎖契約。
    const auto read_descriptor=[&](std::uint64_t handle)->std::optional<D3D12State::Descriptor>{
        const auto [heap,index]=heap_at(handle,false);if(!heap)return std::nullopt;
        return d3d12_read_descriptor(bridge,*heap,index);
    };
    const auto resource_at=[&](std::uint64_t address)->std::pair<std::uint64_t,std::uint64_t>{
        const auto granule=address>>16;auto& hit=bridge.address_hits[granule&(bridge.address_hits.size()-1)];
        if(hit.granule==granule+1){
            const auto& resource=*hit.resource;
            if(address>=resource.address && address<resource.address+std::max<std::uint64_t>(resource.width,1))return {hit.object,address-resource.address};
        }
        // 不在查詢時刪除失效項目：資源釋放時已即時移除。
        auto it=bridge.addresses.upper_bound(address);if(it==bridge.addresses.begin())return {0,0};--it;
        const auto found=bridge.resources.find(it->second);
        if(found==bridge.resources.end() || found->second.address!=it->first)return {0,0};
        const auto& resource=found->second;if(address>=resource.address+std::max<std::uint64_t>(resource.width,1))return {0,0};
        hit={granule+1,found->first,&resource};
        return {found->first,address-resource.address};
    };
    // UPLOAD 堆積：GPU 讀取前以客體後備記憶體更新影子資源；READBACK：GPU 寫入後回寫。
    // 同一次服務呼叫（一次 ExecuteCommandLists 重播）期間客體不會改寫已提交的上傳資料：每個資源只上傳實際用到的範圍，
    // 已上傳的範圍不重複複製；下一次呼叫重新上傳（客體可能已寫入新資料）。
    std::map<std::uint64_t,std::vector<std::pair<std::uint64_t,std::uint64_t>>> uploaded;
    // 保留緩衝的磚別名（見 TileStorage::tile_alias）：對映變動後、下一次使用前重新判定。別名物件一換（建立、重建、撤除），指向這個資源的
    // 描述元都要重新解析（鏡像只在描述元改寫時解析）：掃描描述元堆積把它們標成待更新，下一次綁定時換成新的後端資源。
    // 重建之間至少隔 0.5 秒（期間走原本的複製路徑），持續改對映的程式不會每次都重建；建立失敗的資源不再嘗試。
    // 診斷：X64ARM_TRACE_D3D12_TILE_ALIAS=1 印出每次建立／撤除。
    // 走訪描述元表鏡像中引用這個資源的項目。
    // SRV／UAV 以資源物件比對；CBV 存的是 GPU 位址（數值槽或一般槽），落在這個資源的位址範圍內者一併重新解析（只有開了 CBV 鏡像的堆積）。
    const auto references_resource=[](const D3D12State::Resource& r,std::uint64_t object,D3D12State::Heap& table,std::size_t i){
        if(table.dirty.empty() || i>=table.count || i>=table.descriptors.size())return false;
        const auto inside=[&](const D3D12State::Descriptor& d){
            return d.type==D3D12State::Descriptor::Type::Constant && std::atomic_ref<bool>(table.constant_mirror).load(std::memory_order_relaxed) &&
                r.address && d.address>=r.address && d.address-r.address<r.width;};
        if(const auto word=d3d12_load_word(table,i))return inside(d3d12_decode_word(word));
        return table.descriptors[i].resource==object || inside(table.descriptors[i]);
    };
    const auto visit_mirrored=[&](D3D12State::Resource& r,std::uint64_t object,auto&& visit){
        for(auto& entry:bridge.heaps){auto& table=entry.second;const auto count=std::min<std::size_t>(table.count,table.descriptors.size());
            for(std::size_t i=0;i<count;++i)if(references_resource(r,object,table,i))visit(table,i);}
    };
    // 保留緩衝換成另一個後端緩衝：舊緩衝由後端留到先前的命令完成，已解析過的描述元依命令順序改寫成新位址。
    const auto replace_tile_buffer=[&](D3D12State::Resource& r,std::uint64_t object,std::shared_ptr<GraphicsResource> next){
        auto& storage=*r.reserved;auto previous=r.gpu;++storage.replaced;
        {const std::lock_guard lock(bridge.resource_lock(object));r.gpu=std::move(next);}
        native.graphics_tile_buffer_replaced(r.gpu,previous);
        if(!storage.mirrored)return;
        storage.mirrored=false;D3D12TileTimer timer("換緩衝：改寫描述元");
        for(auto& entry:bridge.heaps){
            auto& table=entry.second;const auto* const tags=table.mirror_tags.data();
            for(std::uint32_t begin=0;begin<table.mirror_tag_end;begin+=64){
                const auto end=std::min(table.mirror_tag_end,begin+64);std::uint32_t found=0;
                for(auto i=begin;i<end;++i)found|=static_cast<std::uint32_t>(tags[i]==storage.tag);
                if(found)for(auto i=begin;i<end;++i)if(tags[i]==storage.tag){++timer.items;table.ordered.push_back(i);D3D12State::mark_dirty(table,i);}
            }
        }
    };
    // 尚無任何磚對映的保留緩衝：同一裝置共用一個最大長度的全零緩衝，不必各自建立。
    const auto zero_tile_buffer=[&](D3D12State::Device& device)->std::shared_ptr<GraphicsResource>{
        const auto zeros=d3d12_zero_pages();
        if(!device.zero_tiles && !zeros.empty()){
            constexpr std::size_t largest=std::size_t{256}<<20;const std::pair<std::size_t,std::span<std::uint8_t>> first{0,zeros};
            const std::shared_ptr<void> owner(static_cast<void*>(zeros.data()),[](void*){}); // 零分頁活到程序結束
            if(auto pages=detail::host_composed_pages(largest,{owner},std::span(&first,1),zeros.size(),zeros))
                device.zero_tiles=native.graphics_tile_buffer(pages,std::span<std::uint8_t>(static_cast<std::uint8_t*>(pages.get()),largest),static_cast<std::uint32_t>(largest));
        }
        return device.zero_tiles;
    };
    // 依目前對映組成緩衝：全部磚連續對映到同一塊堆積分頁時直接指向該段；否則以 VM 對映組合，空隙指向共用零分頁。
    const auto compose_tile_buffer=[&](D3D12State::Resource& r,std::uint64_t object)->std::shared_ptr<GraphicsResource>{
        const auto& tiles=r.reserved->host_tiles;const auto zeros=d3d12_zero_pages();if(zeros.empty())return nullptr;
        const auto width=static_cast<std::uint32_t>(r.width);const auto page=static_cast<std::uint64_t>(getpagesize());
        const auto bytes=static_cast<std::size_t>((r.width+page-1)&~(page-1)),total=static_cast<std::size_t>((r.width+65535)&~UINT64_C(65535));
        if(tiles.empty())return zero_tile_buffer(bridge.devices.at(bridge.objects.at(object).device));
        std::vector<std::pair<std::size_t,std::span<std::uint8_t>>> segments;std::vector<std::shared_ptr<void>> owners;const void* last=nullptr;
        for(const auto& [tile,page_of]:tiles){
            const auto offset=std::size_t{tile}*65536;if(offset>=total)return nullptr;
            if(!segments.empty() && last==page_of.owner.get() && segments.back().first+segments.back().second.size()==offset &&
               segments.back().second.data()+segments.back().second.size()==page_of.at){segments.back().second={segments.back().second.data(),segments.back().second.size()+65536};continue;}
            segments.emplace_back(offset,std::span<std::uint8_t>(page_of.at,65536));last=page_of.owner.get();
            if(std::find(owners.begin(),owners.end(),page_of.owner)==owners.end())owners.push_back(page_of.owner);
        }
        if(segments.size()==1 && segments[0].second.size()==total){
            const D3D12TileTimer timer("直接使用堆積分頁");return native.graphics_tile_buffer(owners[0],segments[0].second.first(bytes),width);}
        D3D12TileTimer timer("組合分頁");timer.items=segments.size();
        auto pages=detail::host_composed_pages(total,std::move(owners),segments,zeros.size(),zeros);if(!pages)return nullptr;
        return native.graphics_tile_buffer(pages,std::span<std::uint8_t>(static_cast<std::uint8_t*>(pages.get()),bytes),width);
    };
    // 改回整塊配置（與後端不支援分頁承載時相同）：複製已對映的內容，之後的對映走 graphics_update_tile_mappings 與 cpu_tiles。
    const auto detach_tile_pages=[&](D3D12State::Resource& r,std::uint64_t object){
        auto& storage=*r.reserved;if(!storage.host_pages)return;
        const D3D12TileTimer timer("改回整塊配置");
        GraphicsResourceDesc d;d.dimension=1;d.width=static_cast<std::uint32_t>(r.width);d.bind=0x0c;
        auto next=native.graphics_resource_reserved(d,r.width);if(!next)throw std::bad_alloc{};
        for(const auto& [low,high]:d3d12_mapped_ranges(r,0,r.width))
            native.graphics_copy(GraphicsView{next},GraphicsView{r.gpu},{static_cast<std::uint32_t>(low),0,0},{static_cast<std::uint32_t>(low),0,0,static_cast<std::uint32_t>(high),1,1});
        storage.host_pages=false;storage.host_tiles.clear();storage.tile_alias_stale=true;replace_tile_buffer(r,object,std::move(next));
    };
    // GPU 寫入前：未對映的磚指向共用零分頁，不可寫入。範圍已全部對映就直接寫；否則改回整塊配置（緩衝複製與立即值寫入改為略過未對映的部分）。
    const auto tile_write_prepare=[&](D3D12State::Resource& r,std::uint64_t object,std::uint64_t first,std::uint64_t length){
        if(!r.reserved || !r.reserved->host_pages || first>=r.width)return;
        length=std::min(length,r.width-first);const auto ranges=d3d12_mapped_ranges(r,first,length);
        if(ranges.size()!=1 || ranges[0].first!=first || ranges[0].second!=first+length)detach_tile_pages(r,object);
    };
    // 保留緩衝的磚對映是否可延後交給後端（見 TileStorage::tile_native）。X64ARM_D3D12_TILE_SHADOW_DEFER=0 一律立即對映（對照用）。
    const auto tile_native_deferred=[&](const D3D12State::Resource& r){
        static const bool enabled=[] {const auto* defer=std::getenv("X64ARM_D3D12_TILE_SHADOW_DEFER");const auto* alias=std::getenv("X64ARM_D3D12_TILE_ALIAS");
            return (!defer || std::string_view(defer)!="0") && (!alias || std::string_view(alias)!="0");}();
        return enabled && r.reserved && r.dimension==1 && !(r.flags&4U) && !r.reserved->host_capable && !r.reserved->tile_native && !r.reserved->tile_alias_off;
    };
    // 補上延後的對映：後端緩衝到此為止沒有任何磚對映，直接套用目前的狀態（UPLOAD 堆積的磚）即可。
    const auto map_native_tiles=[&](D3D12State::Resource& r){
        if(!r.reserved || r.reserved->tile_native)return;
        r.reserved->tile_native=true;if(r.reserved->cpu_tiles.empty() || !r.gpu || r.reserved->host_capable)return;
        static const bool trace=std::getenv("X64ARM_TRACE_D3D12_TILE_ALIAS")!=nullptr;
        if(trace)std::fprintf(stderr,"[d3d12_tile_alias] 改用 GPU 影子記憶體 寬=%llu UPLOAD 磚=%zu\n",static_cast<unsigned long long>(r.width),r.reserved->cpu_tiles.size());
        std::map<D3D12State::MemoryHeap*,std::vector<GraphicsTileMapping>> batches;D3D12State::MemoryHeap* heap=nullptr;
        const auto holds=[](const D3D12State::MemoryHeap& h,std::uint64_t address){return h.cpu && h.gpu && address>=h.cpu && address-h.cpu<h.size;};
        for(const auto& [tile,address]:r.reserved->cpu_tiles){
            if(!heap || !holds(*heap,address)){heap=nullptr;for(auto& entry:bridge.memory_heaps)if(holds(entry.second,address)){heap=&entry.second;break;}}
            if(!heap)continue; // 堆積已釋放（應用程式錯誤）：該磚維持未對映
            const auto heap_tile=(address-heap->cpu)/65536;auto& operations=batches[heap];
            if(!operations.empty() && operations.back().origin[0]+operations.back().size[0]==tile && operations.back().heap_tile+operations.back().size[0]==heap_tile){++operations.back().size[0];continue;}
            GraphicsTileMapping o;o.origin={tile,0,0};o.size={1,1,1};o.map=true;o.heap_tile=heap_tile;operations.push_back(o);
        }
        for(auto& [target,operations]:batches)native.graphics_update_tile_mappings(r.gpu,target->gpu,std::move(operations));
    };
    const auto refresh_tile_alias=[&](D3D12State::Resource& r,std::uint64_t object){
        static const bool enabled=[] {const auto* text=std::getenv("X64ARM_D3D12_TILE_ALIAS");return !text || std::string_view(text)!="0";}();
        static const bool trace=std::getenv("X64ARM_TRACE_D3D12_TILE_ALIAS")!=nullptr;
        if(!r.reserved || r.reserved->host_pages)return;
        auto& storage=*r.reserved;
        storage.tile_alias_stale=false;storage.tile_alias_pending=false;
        // 對映到 UPLOAD 堆積的磚依「目標連續且來源同一堆積連續」合併成段；各段可來自不同堆積（FH6 的 2 GiB 模型緩衝隨串流陸續對映到
        // 多個 UPLOAD 堆積，原本只接受從第 0 塊起連續對映到同一堆積，對映超過第一個堆積後別名撤除，每次提交整段 GPU 複製、每幀約 1 GB）。
        // signature 是全部 (磚,位址) 的雜湊，bytes 是對映總量：兩者不變就沿用現有別名。段數上限 1024（VM 對映項數）。
        std::uint64_t signature=UINT64_C(1469598103934665603),bytes=0;bool eligible=false;
        std::vector<std::pair<std::size_t,std::span<std::uint8_t>>> segments;std::vector<std::shared_ptr<void>> owners;
        if(enabled && !storage.tile_alias_off && r.dimension==1 && !(r.flags&4U) && r.gpu && r.width && r.width<=UINT64_C(0xffff0000) && !storage.tile_alias_other &&
           !storage.cpu_tiles.empty()){
            constexpr std::size_t segment_limit=1024;
            const auto total=(r.width+65535)&~UINT64_C(65535);
            D3D12State::MemoryHeap* heap=nullptr;std::uint64_t first_tile=0,first_address=0,count=0;eligible=true;
            const auto close=[&]{
                if(!count)return true;
                segments.emplace_back(static_cast<std::size_t>(first_tile*65536),heap->host_bytes.subspan(static_cast<std::size_t>(first_address-heap->cpu),static_cast<std::size_t>(count*65536)));
                if(std::find(owners.begin(),owners.end(),heap->host)==owners.end())owners.push_back(heap->host);
                count=0;return segments.size()<=segment_limit;
            };
            const auto holds=[](const D3D12State::MemoryHeap& h,std::uint64_t address){return h.host && h.cpu && !h.host_bytes.empty() && address>=h.cpu && address-h.cpu<=h.host_bytes.size() && h.host_bytes.size()-(address-h.cpu)>=65536;};
            for(const auto& [tile,address]:storage.cpu_tiles){
                signature=(signature^tile)*UINT64_C(1099511628211);signature=(signature^address)*UINT64_C(1099511628211);
                if(std::uint64_t{tile}*65536+65536>total){eligible=false;break;}
                if(count && tile==first_tile+count && address==first_address+count*65536 && holds(*heap,address)){++count;continue;}
                if(!close()){eligible=false;break;}
                if(!heap || !holds(*heap,address)){
                    heap=nullptr;
                    for(auto& entry:bridge.memory_heaps)if(holds(entry.second,address)){heap=&entry.second;break;}
                    if(!heap){eligible=false;break;}
                }
                first_tile=tile;first_address=address;count=1;
            }
            if(eligible && !close())eligible=false;
            if(eligible)for(const auto& segment:segments)bytes+=segment.second.size();
        }
        if(eligible && storage.tile_alias && storage.tile_alias_base==signature && storage.tile_alias_bytes==bytes)return;
        const bool had=static_cast<bool>(storage.tile_alias);storage.tile_alias.reset();
        if(eligible){
            const auto now=std::chrono::steady_clock::now();
            // 連續變動時最多立即重建 4 次，之後等 500 毫秒沒有重建再試，其間改走複製路徑。
            if(now>=storage.tile_alias_after)storage.tile_alias_burst=0;
            if(storage.tile_alias_burst>=4)storage.tile_alias_pending=true;
            else{
                const auto total=static_cast<std::size_t>((r.width+65535)&~UINT64_C(65535));
                // 空隙零分頁塊：後端釘住整個別名範圍的時間隨 VM 對映項數增加（FH6 的 2 GiB 保留緩衝以 64 KiB 為塊時約 3 萬項，
                // 建立免複製緩衝在核心卡約 10 秒並持有圖形鎖，首幀後全部客體執行緒停住）。X64ARM_D3D12_TILE_ALIAS_ZERO_KB 可覆寫（64～65536）。
                static const std::size_t zero_chunk=[] {
                    std::size_t kilobytes=detail::tile_alias_zero_default_kb;
                    if(const auto* text=std::getenv("X64ARM_D3D12_TILE_ALIAS_ZERO_KB");text && *text){const auto value=std::strtoull(text,nullptr,10);if(value>=64 && value<=65536)kilobytes=static_cast<std::size_t>(value);}
                    return kilobytes*1024;}();
                const auto compose_start=std::chrono::steady_clock::now();auto alias_start=compose_start;
                if(auto pages=detail::host_composed_pages(total,std::move(owners),segments,zero_chunk)){
                    alias_start=std::chrono::steady_clock::now();
                    storage.tile_alias=native.graphics_buffer_alias(pages,std::span<std::uint8_t>(static_cast<std::uint8_t*>(pages.get()),total));
                }
                if(trace)std::fprintf(stderr,"[d3d12_tile_alias] 資源=%llx 組合頁面 %.2f ms、建立免複製緩衝 %.2f ms（零塊 %zu KiB、%zu 段）\n",static_cast<unsigned long long>(object),
                    std::chrono::duration<double,std::milli>(alias_start-compose_start).count(),std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-alias_start).count(),zero_chunk/1024,segments.size());
                storage.tile_alias_after=now+std::chrono::milliseconds(500);++storage.tile_alias_burst;
                if(storage.tile_alias){storage.tile_alias_base=signature;storage.tile_alias_bytes=bytes;}else storage.tile_alias_off=true;
            }
        }
        if(trace && (had || storage.tile_alias || !eligible))std::fprintf(stderr,"[d3d12_tile_alias] 資源=%llx 寬=%llu %s 對映=%llu 位元組 段=%zu 旗標=%x UPLOAD 磚=%zu 其他堆積磚=%u%s\n",static_cast<unsigned long long>(object),
            static_cast<unsigned long long>(r.width),storage.tile_alias?(had?"重建":"建立"):had?"撤除":"不適用",static_cast<unsigned long long>(bytes),segments.size(),r.flags,storage.cpu_tiles.size(),storage.tile_alias_other,
            storage.tile_alias_pending?"（間隔內，稍後重建）":storage.tile_alias_off?"（建立失敗，停用）":"");
        if(!had && !storage.tile_alias)return;
        visit_mirrored(r,object,[](D3D12State::Heap& table,std::size_t i){D3D12State::mark_dirty(table,i);});
    };
    const auto gpu_resource_of=[&](D3D12State::Resource& r,std::uint64_t object,std::uint64_t first,std::uint64_t length,const char* why)->std::shared_ptr<GraphicsResource>{
        if(r.reserved && r.reserved->host_pages){
            if(why[0]=='S' && why[1]=='O')tile_write_prepare(r,object,0,r.width); // 串流輸出的寫入範圍由 GPU 決定
            if(r.reserved->host_pages)return r.gpu;
        }
        if(!r.gpu){GraphicsResourceDesc d;d.dimension=1;d.width=static_cast<std::uint32_t>(r.width);d.bind=0x8c;auto created=native.graphics_resource(d);
            if(created && r.heap_type==2)created->gpu_read_only=true;
            const std::lock_guard lock(bridge.resource_lock(object));r.gpu=std::move(created);}
        if(r.reserved){
            // 串流輸出目標由 GPU 寫入：同樣不可寫進別名尾段的共用零頁，這個資源改回複製路徑。
            if(r.reserved->tile_alias && why[0]=='S' && why[1]=='O'){r.reserved->tile_alias_off=true;r.reserved->tile_alias_stale=true;}
            if(r.reserved->tile_alias_stale)refresh_tile_alias(r,object);
            if(r.reserved->tile_alias){if(trace_stats_uploads)++sync_reads[std::string("tile_alias_")+why];return r.reserved->tile_alias;}
            map_native_tiles(r);
        }
        if(r.cpu && r.uploads() && !r.host_shared && first<r.width){
            // 範圍對齊 4 位元組：Metal 緩衝 blit 要求位移與長度為 4 的倍數，否則後端改走同步等待後直寫。
            // 來源是完整的客體記憶體，多上傳邊界上的位元組不影響內容。
            auto end=length>r.width-first?r.width:first+length;first&=~UINT64_C(3);end=std::min<std::uint64_t>(r.width,(end+3)&~UINT64_C(3));auto& done=uploaded[object];
            if(D3D12Submitter::tracing() && d3d12_submitter_)d3d12_submitter_->stats.upload_steps.fetch_add(done.size(),std::memory_order_relaxed);
            if(std::none_of(done.begin(),done.end(),[&](const auto& range){return range.first<=first && end<=range.second;})){
                thread_local std::vector<std::uint8_t> scratch;const auto size=static_cast<std::size_t>(end-first);if(scratch.size()<size)scratch.resize(size);
                const std::span<std::uint8_t> data(scratch.data(),size);
                // 上傳記憶體已被釋放（應用程式錯誤，或與提交重播同時改映射）：保留影子緩衝原內容，不中止整個提交。
                try{guest.read(GuestAddress{r.cpu+first},data);}catch(const MemoryFault&){return r.gpu;}
                GraphicsView view{r.gpu};view.first=static_cast<std::uint32_t>(first);view.count=static_cast<std::uint32_t>(size);
                // D3D12 規範：ExecuteCommandLists 之後到 GPU 完成前，客體不得改寫被引用的上傳範圍；客體改寫的範圍因此不會被
                // 任何已編碼或在途的命令讀取（重播落後客體，但 fence 在重播與 GPU 完成後才觸發），可直接寫入影子緩衝，
                // 不必以 staging 複製排在命令流中（每次 blit 都會切斷進行中的 render pass）。與實體驅動的 UPLOAD 堆積語義相同。
                // 只限純 UPLOAD 堆積：CPU 可見的自訂堆積也可能被 GPU 寫入，仍依命令順序排入複製。
                if(d3d12_direct_uploads() && r.heap_type==2)native.graphics_write_unused(view,data);
                else native.graphics_write(view,data,static_cast<std::uint32_t>(size),static_cast<std::uint32_t>(size));
                done.emplace_back(first,end);
                if(trace_stats_uploads)sync_reads[std::string("upload_bytes_")+why]+=size;
            }
        }
        // 對映到 UPLOAD 堆積的保留緩衝磚：與 UPLOAD 堆積上的 placed 緩衝相同，GPU 使用前以客體記憶體更新用到的範圍（每次服務呼叫
        // 每個範圍只上傳一次）；後端寫入的是該磚對映的 GPU 影子記憶體（一般緩衝承載時就是緩衝本身）。
        // 相鄰的磚若對映到連續的客體位址（同一 UPLOAD 堆積的連續磚），合併成一段上傳：原本每塊 64 KiB 各自讀取、複製、交給後端，
        // 後端再各配一個 blit 編碼器。Forza Horizon 6 的兩個保留緩衝（1／2 GiB）各把前 32／64 MiB 連續對映到一個 UPLOAD 堆積，
        // 每次提交上千塊、每幀數百 MiB，逐塊處理的成本主導整幀時間。
        // - 來源堆積有宿主分頁（零複製映射，UPLOAD 堆積的預設）：以整個堆積的別名緩衝為來源做 GPU 複製，CPU 不讀取也不複製；
        //   複製依命令順序執行，在 GPU 執行時讀取堆積內容。D3D12 規定在途命令引用的上傳範圍客體不得改寫，其餘範圍之後的提交會再複製。
        // - 其他情形（沒有宿主分頁的堆積、別名建立失敗）：讀客體記憶體，每段上限 4 MiB，一律依命令順序寫入。保留緩衝的影子記憶體
        //   可能還有之前排入、GPU 尚未執行的寫入（改對映前的上傳、取消對映的清零、磚別名複製），不能直接寫入共享記憶體。
        // X64ARM_D3D12_TILE_RUNS=0 恢復逐塊上傳、X64ARM_D3D12_TILE_GPU_COPY=0 不用 GPU 複製（對照用）。
        if(r.reserved && !r.reserved->cpu_tiles.empty() && r.gpu && first<r.width){
            static const bool runs=[] {const auto* text=std::getenv("X64ARM_D3D12_TILE_RUNS");return !text || std::string_view(text)!="0";}();
            static const bool gpu_copies=[] {const auto* text=std::getenv("X64ARM_D3D12_TILE_GPU_COPY");return !text || std::string_view(text)!="0";}();
            constexpr std::uint64_t run_limit=UINT64_C(4)<<20,gpu_run_limit=UINT64_C(1)<<30;
            const auto end=length>r.width-first?r.width:first+length;auto& done=uploaded[object];
            std::uint64_t run_low=0,run_high=0,run_guest=0;D3D12State::MemoryHeap* run_heap=nullptr;
            // 客體位址所在、有宿主分頁的堆積（先查上一次找到的堆積）；別名建立失敗的堆積不再嘗試。
            D3D12State::MemoryHeap* last_heap=nullptr;
            const auto host_heap=[&](std::uint64_t address,std::uint64_t size)->D3D12State::MemoryHeap*{
                if(!gpu_copies || r.width>UINT32_MAX)return nullptr; // 後端複製以 32 位元偏移描述範圍（別名緩衝本身也限制在 4 GiB 內）
                const auto inside=[&](const D3D12State::MemoryHeap& h){return h.host && h.cpu && !h.host_bytes.empty() && address>=h.cpu && address-h.cpu<=h.size && size<=h.size-(address-h.cpu);};
                D3D12State::MemoryHeap* found=last_heap && inside(*last_heap)?last_heap:nullptr;
                if(!found)for(auto& entry:bridge.memory_heaps)if(inside(entry.second)){found=&entry.second;break;}
                if(!found)return nullptr;
                last_heap=found;
                if(!found->host_alias && !found->host_alias_tried){found->host_alias_tried=true;found->host_alias=native.graphics_buffer_alias(found->host,found->host_bytes);}
                return found->host_alias?found:nullptr;
            };
            const auto upload_run=[&](std::uint64_t low,std::uint64_t high,std::uint64_t address)->bool{
                const auto size=static_cast<std::size_t>(high-low);
                if(auto* heap=host_heap(address,size)){
                    const auto source=static_cast<std::uint32_t>(address-heap->cpu);
                    native.graphics_copy(GraphicsView{r.gpu},GraphicsView{heap->host_alias},{static_cast<std::uint32_t>(low),0,0},{source,0,0,static_cast<std::uint32_t>(source+size),1,1});
                    done.emplace_back(low,high);
                    if(trace_stats_uploads){sync_reads[std::string("upload_gpu_bytes_tile_")+why]+=size;++sync_reads[std::string("upload_gpu_runs_tile_")+why];}
                    return true;
                }
                thread_local std::vector<std::uint8_t> scratch;if(scratch.size()<size)scratch.resize(size);
                const std::span<std::uint8_t> data(scratch.data(),size);
                try{guest.read(GuestAddress{address},data);}catch(const std::exception&){return false;} // 堆積已釋放（應用程式錯誤）：保留原內容
                GraphicsView view{r.gpu};view.first=static_cast<std::uint32_t>(low);view.count=static_cast<std::uint32_t>(size);
                native.graphics_write(view,data,static_cast<std::uint32_t>(size),static_cast<std::uint32_t>(size));
                done.emplace_back(low,high);
                if(trace_stats_uploads){sync_reads[std::string("upload_bytes_tile_")+why]+=size;++sync_reads[std::string("upload_runs_tile_")+why];}
                return true;
            };
            const auto flush=[&]{
                if(run_high<=run_low)return;
                // 合併的一段讀取失敗（其中某個堆積已釋放）時改回逐塊，其餘的磚照常上傳。
                if(!upload_run(run_low,run_high,run_guest) && run_high-run_low>65536)
                    for(auto at=run_low;at<run_high;){const auto next=std::min(run_high,(at&~UINT64_C(65535))+65536);upload_run(at,next,run_guest+(at-run_low));at=next;}
                run_low=run_high=0;run_heap=nullptr;
            };
            for(auto it=r.reserved->cpu_tiles.lower_bound(static_cast<std::uint32_t>(first/65536));it!=r.reserved->cpu_tiles.end() && std::uint64_t{it->first}*65536<end;++it){
                const auto tile_first=std::uint64_t{it->first}*65536,tile_end=std::min<std::uint64_t>(tile_first+65536,r.width);
                const auto low=std::max(first,tile_first)&~UINT64_C(3),high=std::min<std::uint64_t>(tile_end,(std::min(end,tile_end)+3)&~UINT64_C(3));
                if(low>=high || std::any_of(done.begin(),done.end(),[&](const auto& range){return range.first<=low && high<=range.second;}))continue;
                const auto address=it->second+(low-tile_first);
                // 同一段必須來自同一個堆積（或都沒有宿主別名）。
                auto* const heap=host_heap(address,high-low);
                if(runs && run_high>run_low && low==run_high && address==run_guest+(run_high-run_low) && heap==run_heap &&
                   high-run_low<=(heap?gpu_run_limit:run_limit) && (!heap || address+(high-low)-heap->cpu<=heap->size)){run_high=high;continue;}
                flush();run_low=low;run_high=high;run_guest=address;run_heap=heap;
            }
            flush();
        }
        return r.gpu;
    };
    // UPLOAD 堆積磚變動依佇列順序套用：有提交執行緒時在 ApplyTileMappings，否則在 UpdateTileMappings／CopyTileMappings 當下。
    const auto apply_cpu_tiles=[&](const D3D12State::TileUpdate& update){
        const auto tiled=bridge.resources.find(update.object);if(tiled==bridge.resources.end())return;
        auto& r=tiled->second;
        if(!r.reserved)return;
        if(update.cpu_tiles.empty() && (r.dimension!=1 || r.reserved->tile_alias_other==update.other_tiles))return;
        r.reserved->tile_alias_other=update.other_tiles;
        auto& tiles=r.reserved->cpu_tiles;
        for(const auto& [tile,address]:update.cpu_tiles){if(address)tiles[tile]=address;else tiles.erase(tile);}
        if(tiles.empty())bridge.cpu_tiled.erase(update.object);else bridge.cpu_tiled.insert(update.object);
        // 對映變了：使用中的別名立刻重新判定（撤除並讓描述元重新解析）；沒有別名時留到下一次使用或提交前。
        r.reserved->tile_alias_stale=true;
        if(r.reserved->tile_alias)refresh_tile_alias(r,update.object);
    };
    // 依佇列順序套用一次對映更新。
    const auto apply_tile_update=[&](const D3D12State::TileUpdate& update){
        const auto found=bridge.resources.find(update.object);auto* const target=found==bridge.resources.end()?nullptr:&found->second;
        // 已釋放的資源不需再套用；其緩衝指向堆積分頁，也不能當成獨立的儲存清除。
        if(!target && update.host_capable)return;
        // 來源磚目前的後端緩衝：以堆積分頁承載者已共用內容（回傳空值），其他來源以複製帶入。
        const auto alias_source=[&](const D3D12State::TileAlias& alias,bool shared)->std::shared_ptr<GraphicsResource>{
            const auto source=bridge.resources.find(alias.object);
            if(source!=bridge.resources.end() && source->second.reserved)return shared && source->second.reserved->host_pages?nullptr:source->second.gpu;
            return shared && alias.host?nullptr:alias.source;
        };
        const auto apply_committed=[&](const std::shared_ptr<GraphicsResource>& gpu){
            for(const auto& alias:update.aliases)if(const auto source=alias_source(alias,false))native.graphics_tile_alias_copy(gpu,alias.tile,source,alias.source_tile);
            for(const auto& [heap,operations]:update.batches)native.graphics_update_tile_mappings(gpu,heap,operations);
        };
        if(target && !update.other_tiles && tile_native_deferred(*target)){apply_cpu_tiles(update);return;} // 內容都在 UPLOAD 堆積：不需要影子，也不需要帶入共用磚
        if(target)map_native_tiles(*target);
        if(!target || !target->reserved || !target->reserved->host_pages){apply_committed(target?target->gpu:update.resource);apply_cpu_tiles(update);return;}
        auto& storage=*target->reserved;
        apply_cpu_tiles(update); // 之後若改回整塊配置，UPLOAD 堆積的磚由 cpu_tiles 上傳
        if(update.host_failed){detach_tile_pages(*target,update.object);apply_committed(target->gpu);return;}
        bool changed=false;
        for(const auto& [tile,host]:update.host_tiles){
            const auto at=storage.host_tiles.find(tile);
            if(!host.at){if(at!=storage.host_tiles.end()){storage.host_tiles.erase(at);changed=true;}}
            else if(at==storage.host_tiles.end()){storage.host_tiles.emplace(tile,host);changed=true;}
            else if(at->second.at!=host.at || at->second.owner!=host.owner){at->second=host;changed=true;}
        }
        if(changed){
            if(auto next=compose_tile_buffer(*target,update.object))replace_tile_buffer(*target,update.object,std::move(next));
            else{
                // 組合失敗（宿主位址空間或 Metal 緩衝不足）：舊緩衝仍是上一次的對映，先從它複製再套用這次更新。
                detach_tile_pages(*target,update.object);apply_committed(target->gpu);return;
            }
        }
        for(const auto& alias:update.aliases)if(const auto source=alias_source(alias,true))native.graphics_tile_alias_copy(target->gpu,alias.tile,source,alias.source_tile);
    };
    const auto gpu_resource=[&](std::uint64_t object,std::uint64_t first=0,std::uint64_t length=UINT64_MAX,const char* why="other")->std::shared_ptr<GraphicsResource>{
        return gpu_resource_of(bridge.resources.at(object),object,first,length,why);
    };
    const auto read_back=[&](std::uint64_t object){
        auto& r=bridge.resources.at(object);if(!r.cpu || !r.gpu || r.host_shared)return;
        const auto data=native.graphics_read(GraphicsView{r.gpu});guest.write(GuestAddress{r.cpu},std::span<const std::uint8_t>(data).first(std::min<std::size_t>(data.size(),static_cast<std::size_t>(r.width))));
    };
    if(kind==Kind::SwapChain){
        auto& swap=bridge.swaps.at(self);
        const auto clock_now=[&]{return runtime_.host_clock?detail::monotonic_ticks():runtime_.clock_ticks;};
        if(member=="Present" || member=="Present1"){
            trace_event_operation('F',self,resident_context_key(state),0);
            if(auto* wait_trace=d3d12_fence_wait_trace()){static std::mutex trace_mutex;const std::lock_guard trace_lock(trace_mutex);std::fprintf(wait_trace,"P %.6f\n",d3d12_trace_seconds());std::fflush(wait_trace);}
            // 已呈現畫面的程序以 USER_INTERACTIVE 承載客體（見 execution_policy 的 presented 判斷）。這個標記原本只有 D3D11 的 Present 會設，
            // D3D12 程式（《電馭叛客》《暗影》）的 vCPU worker 因此一直留在繼承的 DEFAULT（ps -M 顯示 31T），宿主有其他負載時整輪偏慢。
            // D3D12 不依呈現執行緒做判斷，只需要非零值；同程序若另有 D3D11 交換鏈，會由它的 Present 改寫成實際執行緒。
            if(!__atomic_load_n(&present_thread_,__ATOMIC_RELAXED))__atomic_store_n(&present_thread_,UINT64_MAX,__ATOMIC_RELAXED);
            if(trace_graphics_errors && (swap.frames<8 || !(swap.frames%64)))std::fprintf(stderr,"[d3d12] Present frame=%llu t=%.3f sync=%u flags=%#x window=%#llx known=%d\n",static_cast<unsigned long long>(swap.frames),
                std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(),u32(1),u32(2),static_cast<unsigned long long>(swap.window),gui_.windows.contains(swap.window)?1:0);
            if(trace_frame_draws && (submit_job || !d3d12_submitter_)){
                frame_written.clear();
                std::array<std::uint64_t,6> n{};for(unsigned i=0;i<n.size();++i)n[i]=frame_draws[i].exchange(0,std::memory_order_relaxed);
                if(n[0]>1000)d3d12_scene_frames().fetch_add(1,std::memory_order_relaxed);
                std::fprintf(stderr,"[d3d12_frame] frame=%llu t=%.3f 直接=%llu 間接=%llu 運算=%llu 述詞略過=%llu 零元素=%llu 元素=%llu 最小視埠寬=%llu\n",static_cast<unsigned long long>(swap.frames),
                    std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(),static_cast<unsigned long long>(n[0]),static_cast<unsigned long long>(n[1]),
                    static_cast<unsigned long long>(n[2]),static_cast<unsigned long long>(n[3]),static_cast<unsigned long long>(n[4]),static_cast<unsigned long long>(n[5]),
                    [&]{const auto v=frame_viewport.exchange(UINT64_MAX,std::memory_order_relaxed);return static_cast<unsigned long long>(v==UINT64_MAX?0:v>>32);}());
            }
            // 診斷：X64ARM_TRACE_GRAPHICS_STATS=1 每 64 幀輸出 Metal 後端累計統計（GPU 忙碌、CPU 等待、命令執行緒同步、encoder 斷點），與 D3D11 相同。
            static const bool trace_stats=[] {const auto* value=std::getenv("X64ARM_TRACE_GRAPHICS_STATS");return value && std::string_view(value)=="1";}();
            if(trace_stats && !(swap.frames%64)){
                std::string reads;for(const auto& [why,count]:sync_reads)reads+=why+":"+std::to_string(count)+",";
                std::fprintf(stderr,"[d3d12_sync] frames=%llu %s\n",static_cast<unsigned long long>(swap.frames),reads.empty()?"none":reads.c_str());
                std::fprintf(stderr,"[d3d12_metal] frames=%llu t=%.3f %s",static_cast<unsigned long long>(swap.frames),
                std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(),native.statistics().c_str());
            }
            if(u32(2)&1)return finish(ok); // DXGI_PRESENT_TEST。
            // 非同步提交：Present 與 ExecuteCommandLists 同樣排入提交執行緒，依序在該幀的重播之後呈現；客體立即取得下一張
            // 背景緩衝。在途 Present 超過 3（DXGI 預設最大幀延遲）才等，原本在全停中等佇列清空，全部 worker 一起停 20 ms 以上。
            // 提交執行緒的工作以 arguments[3] 帶入當時的緩衝索引（bit 0～31）與視窗是否存在（bit 32）。
            const auto frame_view=[&](std::uint32_t index){return GraphicsView{bridge.resources.at(swap.buffers[index]).gpu};};
            const auto present=[](NativeGraphics& producer,NativeOpenGlContext& surface,const GraphicsView& view,std::uint32_t interval,bool visible){
                auto started=D3D12Submitter::stall_us()?D3D12Submitter::now_ns():0;
                producer.graphics_handoff(surface,view);
                // 診斷：X64ARM_TRACE_D3D12_PRESENT_DUMP=<目錄> 時，每 120 次呈現讀回一次當下後方緩衝（最多 8 張），
                // 存成原始像素檔，用來分辨遊戲交出的畫面本身是否就是空的（相對於呈現路徑出錯）。
                if(static const char* const dump=std::getenv("X64ARM_TRACE_D3D12_PRESENT_DUMP");dump && *dump){
                    static std::atomic<unsigned> presents{},dumps{};
                    // 間隔可由 X64ARM_TRACE_D3D12_PRESENT_DUMP_EVERY 指定（預設 120 次呈現）。
                    static const unsigned every=[]{const char* text=std::getenv("X64ARM_TRACE_D3D12_PRESENT_DUMP_EVERY");const auto value=text?std::strtoul(text,nullptr,10):0UL;return value?static_cast<unsigned>(value):120U;}();
                    const auto n=presents.fetch_add(1,std::memory_order_relaxed);
                    if(n%every==every/2 && dumps.fetch_add(1,std::memory_order_relaxed)<12){
                        try{
                            const auto pixels=producer.graphics_read(view);
                            std::ofstream out(std::filesystem::path(dump)/("present-"+std::to_string(n)+".raw"),std::ios::binary);
                            out.write(reinterpret_cast<const char*>(pixels.data()),static_cast<std::streamsize>(pixels.size()));
                            // 原始像素的位元組順序依交換鏈格式（28 為 R、G、B、A；87 為 B、G、R、A；24 為 10:10:10:2）：另存寬、高與 DXGI 格式供轉檔工具判讀。
                            if(view.resource){
                                const auto& desc=view.resource->desc;
                                std::ofstream(std::filesystem::path(dump)/("present-"+std::to_string(n)+".raw.txt"))<<desc.width<<' '<<desc.height<<' '<<desc.format<<'\n';
                                std::fprintf(stderr,"[d3d12] present dump %u bytes=%zu width=%u height=%u format=%u\n",n,pixels.size(),desc.width,desc.height,desc.format);
                            }else std::fprintf(stderr,"[d3d12] present dump %u bytes=%zu\n",n,pixels.size());
                        }catch(const std::exception& error){std::fprintf(stderr,"[d3d12] present dump 失敗：%s\n",error.what());}
                    }
                }
                D3D12Submitter::stall("present_producer_handoff",started);
                if(started)started=D3D12Submitter::now_ns();
                surface.swap_interval(interval?1:0);
                if(visible)surface.graphics_present(view);
                D3D12Submitter::stall("present_surface",started);
                if(started)started=D3D12Submitter::now_ns();
                surface.graphics_handoff(producer,view);
                D3D12Submitter::stall("present_return_handoff",started);
            };
            if(submit_job){
                if(auto& pass_stats=d3d12_pass_stats();pass_stats.dir && *pass_stats.dir){
                    const auto presented=pass_stats.presents.fetch_add(1,std::memory_order_relaxed)+1;
                    if(!(presented&15U)){std::error_code ignored;if(std::filesystem::remove(std::filesystem::path(pass_stats.dir)/"trigger",ignored))pass_stats.frame.store(presented+1,std::memory_order_relaxed);}
                }
                // 診斷：X64ARM_TRACE_D3D12_TEXTURE_STATS=<目錄> 在第 X64ARM_TRACE_D3D12_TEXTURE_STATS_FRAME 次呈現（預設 600）前，
                // 讀回所有 960×540 以上的 2D 紋理（子資源 0），列出取樣字的相異數、零字比例與首字，並存原始像素檔；
                // 用來分辨場景深度／GBuffer 等中間結果是否被寫入（畫面整片均勻時）。
                if(static const char* const stats_dir=std::getenv("X64ARM_TRACE_D3D12_TEXTURE_STATS");stats_dir && *stats_dir){
                    static std::atomic<unsigned> stat_presents{};
                    static const unsigned stat_frame=[]{const char* text=std::getenv("X64ARM_TRACE_D3D12_TEXTURE_STATS_FRAME");return text?static_cast<unsigned>(std::strtoul(text,nullptr,10)):600U;}();
                    if(stat_presents.fetch_add(1,std::memory_order_relaxed)==stat_frame){
                        std::filesystem::create_directories(stats_dir);
                        for(const auto& [object,r]:bridge.resources){
                            if(r.dimension!=3 || r.width<960 || r.height<540 || !r.gpu)continue;
                            try{
                                const auto pixels=native.graphics_read(GraphicsView{r.gpu});
                                const auto words=pixels.size()/4;std::set<std::uint32_t> distinct;std::size_t zero=0,sampled=0;
                                for(std::size_t i=0;i<words;i+=std::max<std::size_t>(1,words/4096)){std::uint32_t w;std::memcpy(&w,pixels.data()+i*4,4);distinct.insert(w);zero+=w==0;++sampled;}
                                std::uint32_t first=0;if(words)std::memcpy(&first,pixels.data(),4);
                                std::fprintf(stderr,"[d3d12_texstat] object=%#llx format=%u %llux%u levels=%u flags=%#x heap=%u bytes=%zu distinct=%zu zero=%.3f first=%08x\n",
                                    static_cast<unsigned long long>(object),r.format,static_cast<unsigned long long>(r.width),r.height,r.levels,r.flags,r.heap_type,pixels.size(),distinct.size(),sampled?static_cast<double>(zero)/static_cast<double>(sampled):0.0,first);
                                std::ofstream out(std::filesystem::path(stats_dir)/("tex-"+std::to_string(object)+"-f"+std::to_string(r.format)+"-"+std::to_string(r.width)+"x"+std::to_string(r.height)+".raw"),std::ios::binary);
                                out.write(reinterpret_cast<const char*>(pixels.data()),static_cast<std::streamsize>(pixels.size()));
                            }catch(const std::exception& error){std::fprintf(stderr,"[d3d12_texstat] object=%#llx format=%u %llux%u 讀回失敗：%s\n",static_cast<unsigned long long>(object),r.format,static_cast<unsigned long long>(r.width),r.height,error.what());}
                        }
                    }
                }
                try{
                    const auto view=frame_view(static_cast<std::uint32_t>(arg(3)));
                    const auto interval=u32(1);
                    const bool visible=(arg(3)>>32)&1U;
                    static const bool present_on_encoder=[] {
                        const auto* value=std::getenv("X64ARM_D3D12_PRESENT_ENCODER");
                        return !value || std::string_view(value)!="0";
                    }();
                    if(present_on_encoder && device.pool && graphics_guard.owns_lock()){
                        // 與前後繪製共用編碼順序。工作持有本次表面與緩衝，提交執行緒放開圖形鎖才等特定票號。
                        // 完成前仍算在途 Present，ResizeBuffers／Release 沿原提交清空契約。
                        const auto producer=device.native,surface=swap.native;
                        producer->graphics_post([present,surface,view,interval,visible](NativeGraphics& backend){
                            present(backend,*surface,view,interval,visible);
                        });
                        const auto ticket=producer->graphics_ticket();
                        graphics_guard.unlock();
                        producer->graphics_sync_until(ticket);
                    }else present(native,*swap.native,view,interval,visible);
                    // 對照（X64ARM_D3D12_PRESENT_GPU_WAIT=1，預設關閉）：呈現後等 GPU 完成該幀才算離開在途，搭配在途上限 1，
                    // 讓客體最多領先 GPU 一幀；用來判定「客體領先 GPU 太多幀」是否為畫面缺漏的成因。
                    if(static const bool gpu_wait=[] {const auto* value=std::getenv("X64ARM_D3D12_PRESENT_GPU_WAIT");return value && std::string_view(value)=="1";}();gpu_wait){
                        std::unique_lock<GraphicsMutex> relock(graphics_mutex(),std::defer_lock);if(!graphics_guard.owns_lock())lock_graphics(relock);
                        device.native->graphics_flush(true);
                    }
                }
                catch(const std::exception& error){note(std::string("d3d12_note=Present 失敗：")+error.what());}
                if(const auto frame=submit_job->frame){
                    std::shared_ptr<const std::atomic<bool>> done;
                    try{std::unique_lock<GraphicsMutex> relock(graphics_mutex(),std::defer_lock);if(!graphics_guard.owns_lock())lock_graphics(relock);done=device.native->graphics_fence();}
                    catch(const std::exception& error){note(std::string("d3d12_note=Present 完成旗標失敗：")+error.what());}
                    if(d3d12_submitter_){const std::lock_guard lock(d3d12_submitter_->mutex);frame->gpu=done;frame->encoded=true;}
                    if(d3d12_submitter_)d3d12_submitter_->idle.notify_all();
                    // 幀延遲等待物件：該幀 GPU 完成後才釋放一格（DXGI：「交換鏈完成呈現一幀」時發出訊號），由客體端的 GPU 完成輪詢套用。
                    if(swap.latency_identity)queue_gpu_signal(memory,done,self,[this,identity=swap.latency_identity](GuestMemory&){
                        if(const auto semaphore=runtime_.wait_states.find(identity);semaphore!=runtime_.wait_states.end())semaphore->second.release_semaphore(1,nullptr,true);},false,true);
                }
                return std::nullopt;
            }
            // 幀延遲等待物件：Present 排入後釋放一格（狀態已因全部 handle 關閉而回收時停止追蹤）。
            const auto release_latency=[&]{
                if(!swap.latency_identity)return;
                const auto semaphore=runtime_.wait_states.find(swap.latency_identity);
                if(semaphore==runtime_.wait_states.end()){swap.latency_identity=0;return;}
                semaphore->second.release_semaphore(1,nullptr,true);
            };
            // 在途上限：可等待交換鏈依 SetMaximumFrameLatency，其餘為 DXGI 預設 3。
            static const bool present_gpu_wait=[] {const auto* value=std::getenv("X64ARM_D3D12_PRESENT_GPU_WAIT");return value && std::string_view(value)=="1";}();
            // 診斷：X64ARM_D3D12_FRAME_LATENCY_LIMIT=<1～16> 覆寫在途幀上限（對照用）；X64ARM_TRACE_DXGI_LATENCY=1 列出交換鏈旗標與幀延遲設定。
            static const unsigned limit_override=[] {const auto* value=std::getenv("X64ARM_D3D12_FRAME_LATENCY_LIMIT");
                return value?static_cast<unsigned>(std::clamp<unsigned long>(std::strtoul(value,nullptr,10),0UL,16UL)):0U;}();
            const unsigned inflight_limit=limit_override?limit_override:present_gpu_wait?1U:(swap.flags&0x40U)?swap.latency:3U;
            if(d3d12_trace_latency() && swap.frames<2)std::fprintf(stderr,"[dxgi_latency] present swap=0x%llx flags=0x%x latency=%u limit=%u waitable=%d\n",
                static_cast<unsigned long long>(self),swap.flags,swap.latency,inflight_limit,swap.latency_identity!=0);
            if(d3d12_submitter_){
                auto& submitter=*d3d12_submitter_;
                D3D12Submitter::Job job;job.method=&d3d12_present_method;
                job.queue=swap.queue;
                job.arguments={self,u32(1),u32(2),std::uint64_t{swap.index}|(gui_.windows.contains(swap.window)?UINT64_C(1)<<32:0)};
                if(graphics_guard.owns_lock())graphics_guard.unlock(); // 等在途 Present 時提交執行緒需要圖形鎖。
                {
                    std::unique_lock lock(submitter.mutex);
                    if(submitter.presents>=inflight_limit && !submitter.stalled()){
                        const auto start=D3D12Submitter::timed()?D3D12Submitter::now_ns():0;
                        submitter.idle.wait(lock,[&]{return submitter.presents<inflight_limit || submitter.stalled();});
                        if(start)submitter.stats.present_wait.fetch_add(D3D12Submitter::now_ns()-start,std::memory_order_relaxed);
                        D3D12Submitter::stall("guest_present_inflight",start);
                    }
                    // GPU 尚未完成的幀達上限時先等最舊的一幀完成（GPU 依序完成）；未開啟 X64ARM_D3D12_FRAME_LATENCY_GPU 時只限制未編碼的 Present。
                    if(d3d12_frame_latency_gpu()){
                        const auto retire=[&]{while(!swap.inflight.empty()){const auto& front=*swap.inflight.front();
                            if(!front.encoded || (front.gpu && !front.gpu->load(std::memory_order_acquire)))break;swap.inflight.pop_front();}};
                        retire();
                        if(swap.inflight.size()>=inflight_limit){
                            const auto start=D3D12Submitter::timed()?D3D12Submitter::now_ns():0;
                            // GPU 完成旗標沒有通知：以 0.25 ms 間隔重查（與 GPU 完成通知的輪詢間隔相同）；編碼完成時提交執行緒會喚醒。
                            while(retire(),swap.inflight.size()>=inflight_limit && !submitter.stalled())submitter.idle.wait_for(lock,std::chrono::microseconds(250));
                            if(start)submitter.stats.present_wait.fetch_add(D3D12Submitter::now_ns()-start,std::memory_order_relaxed);
                            D3D12Submitter::stall("guest_present_gpu_frames",start);
                        }
                        job.frame=std::make_shared<D3D12State::SwapChain::InflightFrame>();swap.inflight.push_back(job.frame);
                    }
                    ++submitter.presents;
                }
                const bool deferred_latency=job.frame!=nullptr;
                d3d12_enqueue(submitter,std::move(job),false);
                swap.index=(swap.index+1)%static_cast<std::uint32_t>(swap.buffers.size());++swap.frames;swap.present_ticks=clock_now();if(!deferred_latency)release_latency();return finish(ok);
            }
            try{present(native,*swap.native,frame_view(swap.index),u32(1),gui_.windows.contains(swap.window));}
            catch(const std::exception& error){runtime_.module_events.push_back(std::string("d3d12_note=Present 失敗：")+error.what());return finish(fail);}
            swap.index=(swap.index+1)%static_cast<std::uint32_t>(swap.buffers.size());++swap.frames;swap.present_ticks=clock_now();release_latency();return finish(ok);
        }
        if(member=="GetBuffer"){if(!arg(3))return finish(pointer_error);store(arg(3),64,0);if(u32(1)>=swap.buffers.size())return finish(invalid);return finish(query(swap.buffers[u32(1)],arg(2),arg(3)));}
        if(member=="GetCurrentBackBufferIndex")return finish(swap.index);
        if(member=="GetHwnd"){if(!arg(1))return finish(pointer_error);store(arg(1),64,swap.window);return finish(ok);}
        if(member=="GetDesc1"){if(!arg(1))return finish(pointer_error);auto desc=swap.desc1;std::memcpy(desc.data(),&swap.width,4);std::memcpy(desc.data()+4,&swap.height,4);std::memcpy(desc.data()+8,&swap.format,4);memory.write(GuestAddress{arg(1)},desc);return finish(ok);}
        if(member=="GetDesc"){
            if(!arg(1))return finish(pointer_error);memory.fill(GuestAddress{arg(1)},0,72);
            // RefreshRate、ScanlineOrdering、Scaling 與 Windowed 取顯示身分的目前狀態（全螢幕切換、ResizeTarget 後會改變）。
            (void)detail::dxgi_display_swap_fullscreen_desc(d3d11_.get(),self,swap.fullscreen);
            const auto word=[&](unsigned at){std::uint32_t value;std::memcpy(&value,swap.desc1.data()+at,4);return value;};
            const auto full=[&](unsigned at){std::uint32_t value;std::memcpy(&value,swap.fullscreen.data()+at,4);return value;};
            store(arg(1),32,swap.width);store(arg(1)+4,32,swap.height);store(arg(1)+8,32,full(0));store(arg(1)+12,32,full(4));store(arg(1)+16,32,swap.format);
            store(arg(1)+20,32,full(8));store(arg(1)+24,32,full(12));store(arg(1)+28,32,1);
            store(arg(1)+36,32,word(24));store(arg(1)+40,32,static_cast<std::uint32_t>(swap.buffers.size()));store(arg(1)+48,64,swap.window);store(arg(1)+56,32,full(16));store(arg(1)+60,32,word(36));store(arg(1)+64,32,swap.flags);return finish(ok);
        }
        if(member=="ResizeBuffers" || member=="ResizeBuffers1"){
            const auto count=u32(1)?u32(1):static_cast<std::uint32_t>(swap.buffers.size());const auto window=gui_.windows.find(swap.window);
            if(count<2 || count>16)return finish(invalid);
            // 兩種 ResizeBuffers 均在完整服務內執行。外部仍有參照時不得撤銷任何既有緩衝。
            for(const auto buffer:swap.buffers)
                if(detail::guest_reference::count(memory,buffer+X64ARM_D3D12_OBJECT_REFERENCES)!=1)return finish(0x887a0001U);
            const auto width=u32(2)?u32(2):window!=gui_.windows.end()?window->second.width:swap.width;
            const auto height=u32(3)?u32(3):window!=gui_.windows.end()?window->second.height:swap.height;
            try{swap_buffers(swap,count,width,height,u32(4)?u32(4):swap.format);}catch(const std::exception& error){runtime_.module_events.push_back(std::string("d3d12_note=ResizeBuffers 失敗：")+error.what());return finish(invalid);}
            // SwapChainFlags（ResizeBuffers 第 6 個、ResizeBuffers1 相同位置）：可等待物件旗標建立後不可變，其餘（ALLOW_MODE_SWITCH 等）更新，
            // 並同步到顯示身分的描述（全螢幕切換依 ALLOW_MODE_SWITCH 選擇目標模式）。
            swap.flags=(u32(5)&~0x40U)|(swap.flags&0x40U);std::memcpy(swap.desc1.data()+44,&swap.flags,4);
            detail::dxgi_display_swap_buffers(d3d11_.get(),self,swap.width,swap.height,swap.format,count,swap.flags);refresh_rate(swap);
            return finish(ok);
        }
        // DXGI 顯示家族：全螢幕狀態、目標模式、所在輸出、限制輸出與父工廠由 D3D11／DXGI 橋接層的顯示身分保存，
        // 轉交 D3D11 交換鏈的同一組處理器（d3d11_display_handlers.inc；該處寫回返回值，完成全螢幕啟用通知）。
        const auto display=[&](std::string_view name,unsigned count){return invoke_d3d11_full(state,memory,WindowsServiceDescriptor{"internal-d3d12-swap",name,count});};
        if(member=="GetFullscreenState"){
            // 協調者已核對顯示身分。以共用的 DXGI 寫回流程處理 ppTarget，無需等上一幀重播完成。
            if(arg(2) && d3d12_local_call_flag()){
                detail::dxgi_display_swap_query(*d3d11_,memory,self,arg(1),arg(2));
                return finish(ok);
            }
            std::array<std::uint8_t,20> current=swap.fullscreen;(void)detail::dxgi_display_swap_fullscreen_desc(d3d11_.get(),self,current);
            std::uint32_t windowed;std::memcpy(&windowed,current.data()+16,4);
            if(arg(2) && !windowed)return display("GetFullscreenState",3);
            if(arg(1))store(arg(1),32,windowed?0:1);
            if(arg(2))store(arg(2),64,0);
            return finish(ok);
        }
        if(member=="SetFullscreenState")return display("SetFullscreenState",3);
        if(member=="ResizeTarget")return display("ResizeTarget",2);
        if(member=="GetContainingOutput")return display("GetContainingOutput",2);
        if(member=="GetRestrictToOutput")return display("GetRestrictToOutput",2);
        if(member=="GetFullscreenDesc")return display("GetFullscreenDesc",2);
        if(member=="GetParent")return display("DxgiGetParent",3);
        if(member=="GetLastPresentCount"){if(!arg(1))return finish(pointer_error);store(arg(1),32,swap.frames);return finish(ok);}
        if(member=="GetFrameStatistics"){
            if(!arg(1))return finish(pointer_error);
            if(!swap.frames)return finish(0x887a000bU); // 尚未呈現：DXGI_ERROR_FRAME_STATISTICS_DISJOINT。
            guest.write(GuestAddress{arg(1)},detail::dxgi_frame_statistics(swap.frames,swap.present_ticks,swap.refresh_numerator,swap.refresh_denominator));return finish(ok);
        }
        if(member=="GetCoreWindow"){if(arg(2))store(arg(2),64,0);return finish(unsupported);}
        if(member=="CheckColorSpaceSupport"){if(!arg(2))return finish(pointer_error);store(arg(2),32,u32(1)==0?1:0);return finish(ok);}
        if(member=="SetColorSpace1")return finish(u32(1)==0?ok:invalid);
        // 背景色：只影響呈現區域外（DXGI_SCALING_NONE 等）露出的部分；保存供查詢。
        if(member=="SetBackgroundColor"){if(!arg(1))return finish(invalid);const auto color=bytes(arg(1),16);std::copy(color.begin(),color.end(),swap.background.begin());return finish(ok);}
        if(member=="GetBackgroundColor"){if(!arg(1))return finish(invalid);memory.write(GuestAddress{arg(1)},std::span<const std::uint8_t>(swap.background));return finish(ok);}
        // 旋轉：呈現路徑不做背景緩衝旋轉，只接受 DXGI_MODE_ROTATION_IDENTITY；其他角度回 DXGI_ERROR_UNSUPPORTED。
        if(member=="SetRotation"){if(!u32(1) || u32(1)>4)return finish(invalid);if(u32(1)!=1)return finish(unsupported);swap.rotation=u32(1);return finish(ok);}
        if(member=="GetRotation"){if(!arg(1))return finish(invalid);store(arg(1),32,swap.rotation);return finish(ok);}
        if(member=="SetSourceSize"){if(!u32(1) || !u32(2) || u32(1)>swap.width || u32(2)>swap.height)return finish(invalid);swap.source_width=u32(1);swap.source_height=u32(2);return finish(ok);}
        if(member=="GetSourceSize"){if(!arg(1) || !arg(2))return finish(invalid);store(arg(1),32,swap.source_width);store(arg(2),32,swap.source_height);return finish(ok);}
        // 最大幀延遲與等待物件只屬於以 FRAME_LATENCY_WAITABLE_OBJECT 建立的交換鏈，其餘回 DXGI_ERROR_INVALID_CALL。
        if(member=="SetMaximumFrameLatency"){
            if(d3d12_trace_latency())std::fprintf(stderr,"[dxgi_latency] set swap=0x%llx flags=0x%x value=%u\n",static_cast<unsigned long long>(self),swap.flags,u32(1));
            if(!(swap.flags&0x40U))return finish(0x887a0001U);if(!u32(1) || u32(1)>16)return finish(invalid);
            if(u32(1)>swap.latency && swap.latency_identity)
                if(const auto semaphore=runtime_.wait_states.find(swap.latency_identity);semaphore!=runtime_.wait_states.end())semaphore->second.release_semaphore(u32(1)-swap.latency,nullptr,true);
            swap.latency=u32(1);return finish(ok);
        }
        if(member=="GetMaximumFrameLatency"){if(!(swap.flags&0x40U))return finish(0x887a0001U);if(!arg(1))return finish(invalid);store(arg(1),32,swap.latency);return finish(ok);}
        if(member=="GetFrameLatencyWaitableObject"){
            if(d3d12_trace_latency())std::fprintf(stderr,"[dxgi_latency] waitable swap=0x%llx flags=0x%x latency=%u\n",static_cast<unsigned long long>(self),swap.flags,swap.latency);
            // 每次呼叫回傳新 handle（呼叫端以 CloseHandle 釋放），共用同一號誌狀態；初值為目前的最大幀延遲。
            if(!(swap.flags&0x40U) || runtime_.wait_objects.size()>=process_handle_limit)return finish(0);
            const auto handle=runtime_.allocate_wait_handle();
            if(!swap.latency_identity || !runtime_.wait_states.contains(swap.latency_identity)){
                WaitObject semaphore;semaphore.kind=WaitObject::Kind::Semaphore;semaphore.maximum=16;semaphore.count=swap.latency;
                runtime_.wait_states.emplace(handle,std::move(semaphore));swap.latency_identity=handle;
            }
            WaitObject object;object.kind=WaitObject::Kind::Semaphore;object.identity=swap.latency_identity;
            runtime_.wait_objects.emplace(handle,std::move(object));return finish(handle);
        }
        // 3×2 轉換矩陣只屬於 CreateSwapChainForComposition 的交換鏈；HWND 交換鏈回 DXGI_ERROR_INVALID_CALL。
        if(member=="SetMatrixTransform" || member=="GetMatrixTransform")return finish(0x887a0001U);
        if(member=="SetHDRMetaData")return finish(ok);
        if(member=="IsTemporaryMonoSupported")return finish(0);
        report("Swap."+std::string(member));return finish(not_implemented);
    }
    if(kind==Kind::Device){
        if(member=="CreatePipelineLibrary"){
            // 空資料建立新庫；資料須為本實作 Serialize 的格式，其他驅動或版本的快取回 DRIVER_VERSION_MISMATCH，損毀回 E_INVALIDARG。
            std::map<std::u16string,std::uint64_t> names;const auto size=arg(2);
            if(size){
                if(!arg(1))return finish(invalid);if(size<20)return finish(driver_version_mismatch);
                const auto data=bytes(arg(1),static_cast<std::size_t>(std::min<std::uint64_t>(size,UINT64_C(64)*1024*1024)));
                if(!std::equal(library_magic.begin(),library_magic.end(),data.begin()))return finish(driver_version_mismatch);
                std::uint32_t count;std::memcpy(&count,data.data()+16,4);std::size_t at=20;
                for(std::uint32_t i=0;i<count;++i){
                    if(at+4>data.size())return finish(invalid);std::uint32_t length;std::memcpy(&length,data.data()+at,4);at+=4;
                    if(length>32768 || at+std::size_t{length}*2>data.size())return finish(invalid);
                    std::u16string name(length,0);std::memcpy(name.data(),data.data()+at,std::size_t{length}*2);at+=std::size_t{length}*2;names.emplace(std::move(name),0);
                }
            }
            if(!arg(4))return finish(false_ok);
            const auto object=create(Kind::PipelineLibrary,self);bridge.libraries[object]=std::move(names);return finish(give(object,arg(3),arg(4)));
        }
        // 駐留管理：Apple Silicon 為統一記憶體，沒有可被換出的顯示記憶體預算，所有 pageable 物件恆駐留；
        // EnqueueMakeResident 因此立即把 fence 推進到要求的值。物件須屬於本裝置的 pageable 種類。
        if(member=="MakeResident" || member=="Evict" || member=="SetResidencyPriority" || member=="EnqueueMakeResident"){
            const bool enqueue=member=="EnqueueMakeResident";const std::uint32_t count=u32(enqueue?2:1);const std::uint64_t list=arg(enqueue?3:2);
            if(enqueue && (u32(1)&~1U))return finish(invalid);if(count && !list)return finish(invalid);
            for(std::uint32_t i=0;i<count;++i){const auto object=bridge.objects.find(load(list+i*8,64));
                if(object==bridge.objects.end() || object->second.kind==Kind::Device || object->second.kind==Kind::Blob || object->second.kind==Kind::SwapChain)return finish(invalid);}
            if(enqueue){
                const auto fence=bridge.fences.find(arg(4));if(fence==bridge.fences.end())return finish(invalid);
                d3d12_signal_fence(memory,arg(4),std::max(fence->second->value.load(std::memory_order_acquire),arg(5)));
            }
            return finish(ok);
        }
        if(member=="GetNodeCount")return finish(1);
        if(member=="GetDescriptorHandleIncrementSize")return finish(descriptor_size);
        if(member=="GetDeviceRemovedReason")return finish(ok);
        if(member=="GetAdapterLuid"){if(arg(1))store(arg(1),64,display_identity::adapter_luid);return finish(arg(1));}
        if(member=="CheckFeatureSupport"){
            const auto feature=u32(1);const auto data=arg(2);const auto size=u32(3);if(!data)return finish(invalid);
            static const bool trace_features=std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS")!=nullptr;
            if(trace_features)std::fprintf(stderr,"[d3d12] CheckFeatureSupport(%u, size %u)\n",feature,size);
            const auto zero=[&](std::uint32_t expected){if(size!=expected)return false;memory.fill(GuestAddress{data},0,expected);return true;};
            switch(feature){
            case 0:{
                // OPTIONS：ResourceBindingTier 3（描述元表對所有類型都接受無上限範圍、整個 heap 鏡像到 argument buffer，
                // SM 6.6 ResourceDescriptorHeap 也需要 Tier 3）；部分引擎在 Tier ≤2 走低階硬體的備援排程路徑（巫師三因此 0 幀）。
                // X64ARM_D3D12_BINDING_TIER3=0 回報 Tier 2 供對照。VA 40 位元、ResourceHeapTier 1。
                static const bool tier3=[]{const char* value=std::getenv("X64ARM_D3D12_BINDING_TIER3");return !value || std::string_view(value)!="0";}();
                // TiledResourcesTier（+12）：placement sparse 可用時 Tier 2——保留資源與磚對映，未對映的磚讀到 0、寫入捨棄（貼圖；
                // 保留緩衝區以一般緩衝區實作，解除對映時清零），著色器的對映狀態回饋（*_S／CheckAccessFullyMapped）與 LOD 鉗制
                // 由 vkd3d 轉成 Metal 的 sparse_sample／sparse_read／sparse_gather 與 min_lod_clamp，MIN／MAX 縮減取樣器由著色器模擬。
                // +52 VPAndRTArrayIndexFromAnyShaderFeedingRasterizerSupportedWithoutGSEmulation：頂點／domain 著色器直接輸出
                // SV_RenderTargetArrayIndex／SV_ViewportArrayIndex（SPIR-V ShaderViewportIndexLayerEXT → Metal render_target_array_index）。
                if(!zero(60))return finish(invalid);store(data+12,32,native.graphics_tiled_supported()?2:0);store(data+16,32,tier3?3:2);
                // TypedUAVLoadAdditionalFormats（+24）：逐格式的結果見 FORMAT_SUPPORT 的 UAV_TYPED_LOAD。
                // PSSpecifiedStencilRefSupported（+20）：SV_StencilRef 輸出對應 Metal 的 [[stencil]]。
                store(data+20,32,native.graphics_stencil_ref_supported()?1:0);store(data+24,32,native.graphics_typed_uav_load_supported()?1:0);
                store(data+28,32,native.graphics_rasterizer_ordered_supported()?1:0); // ROVsSupported：Metal 的 raster_order_group。
                store(data+36,32,40);store(data+52,32,1);store(data+56,32,1);return finish(ok);}
            case 1:if(!zero(16))return finish(invalid);store(data+4,32,1);store(data+8,32,1);store(data+12,32,1);return finish(ok); // ARCHITECTURE：TBDR、UMA、cache coherent。
            case 2:{if(size!=24)return finish(invalid);const auto count=load(data,32),list=load(data+8,64);std::uint32_t best=0;
                for(std::uint64_t i=0;i<count;++i){const auto level=static_cast<std::uint32_t>(load(list+i*4,32));if(level<=d3d12_maximum_feature_level())best=std::max(best,level);}store(data+16,32,best);return finish(best?ok:unsupported);}
            case 3:{
                // FORMAT_SUPPORT：與 D3D11 共用同一份格式能力（依後端實際能力，不支援的格式回報 0，不擲出例外）。
                if(size!=12)return finish(invalid);const auto support=detail::d3d12_format_support(native,static_cast<std::uint32_t>(load(data,32)));
                store(data+4,32,support.support1);store(data+8,32,support.support2);return finish(ok);}
            case 4:if(size!=16)return finish(invalid);store(data+12,32,load(data+4,32)==1 || native.graphics_samples_supported(static_cast<std::uint32_t>(load(data,32)),static_cast<std::uint32_t>(load(data+4,32)))?1:0);return finish(ok);
            case 5:{ // FORMAT_INFO：PlaneCount 是 8 位元欄位。
                if(size!=8)return finish(invalid);const auto planes=detail::dxgi_format_plane_count(static_cast<std::uint32_t>(load(data,32)));
                if(!planes)return finish(invalid);store(data+4,8,planes);return finish(ok);}
            case 6:if(!zero(8))return finish(invalid);store(data,32,40);store(data+4,32,40);return finish(ok);
            // 最高 SM6.6：動態資源、Pack／Unpack、IsHelperLane、WaveSize、WaveMatch／MultiPrefix、Dot2／Dot4Add 已實作並經 GPU 讀回驗證。
            // 尚未支援：計算著色器的導數（Metal kernel 不允許 dfdx，轉譯明確失敗）與資源上的 64 位元原子運算（轉譯報錯）；
            // 對應的選用能力（OPTIONS9／11 的 64 位元原子）維持回報 FALSE。
            case 7:{if(size!=4)return finish(invalid);
                if(std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS"))std::fprintf(stderr,"[d3d12] 查詢著色器模型 0x%x\n",static_cast<unsigned>(load(data,32)));
                store(data,32,std::min<std::uint64_t>(load(data,32),0x66));return finish(ok);}
            case 12:if(size!=4)return finish(invalid);store(data,32,std::min<std::uint64_t>(load(data,32),2));return finish(ok);
            case 16:if(size!=20)return finish(invalid);store(data+4,32,1);store(data+8,32,1);store(data+12,32,1);store(data+16,32,1);return finish(ok);
            case 8:if(!zero(24))return finish(invalid);store(data,32,1);store(data+4,32,32);store(data+8,32,32);store(data+12,32,1024);store(data+16,32,1);store(data+20,32,1);return finish(ok); // OPTIONS1：wave 寬 32（Metal SIMD group）、ExpandedComputeResourceStates、64 位元整數。
            case 20:if(size!=12)return finish(invalid);store(data+8,32,load(data+4,32)==0 || load(data+4,32)==100?1:0);return finish(ok); // 佇列優先權：NORMAL／HIGH。
            // 其餘選項結構：未支援的能力回報 FALSE／tier 0（大小依 d3d12.h）。
            case 18:case 39:if(!zero(8))return finish(invalid);return finish(ok);
            // DISPLAYABLE（28）：DisplayableTexture FALSE（一般貼圖不能直接作為顯示表面，呈現經交換鏈），
            // SharedResourceCompatibilityTier 與 OPTIONS4 相同為 Tier 0。
            case 28:if(!zero(8))return finish(invalid);return finish(ok);
            // OPTIONS11（40）：AtomicInt64OnDescriptorHeapResourceSupported 與 OPTIONS9 的類型化資源 64 位元原子一致。
            case 40:if(!zero(4))return finish(invalid);if(native.graphics_atomic64_supported() && d3d12_atomic64_enabled())store(data,32,1);return finish(ok);
            case 19:case 22:case 36:if(!zero(4))return finish(invalid);return finish(ok);
            case 21:case 30:if(!zero(20))return finish(invalid);return finish(ok);
            // OPTIONS4（23）：+8 Native16BitShaderOpsSupported。DXIL 的原生 16 位元型別與緩衝版面已支援。
            case 23:{if(!zero(12))return finish(invalid);static const bool native16=[]{const char* value=std::getenv("X64ARM_D3D12_NATIVE16");return !value || std::string_view(value)!="0";}(); // half／int16 以 Metal 原生型別執行（cmake/Vkd3dNative16Types.cmake）；=0 只供對照
                if(native16)store(data+8,32,1);return finish(ok);}
            case 27:if(!zero(12))return finish(invalid);return finish(ok);
            // OPTIONS12（41）：EnhancedBarriersSupported（+4）＝TRUE：ID3D12GraphicsCommandList7::Barrier 與 Device10 以初始 layout
            // 建立資源（CreateCommittedResource3／CreatePlacedResource2／CreateReservedResource2）已支援。
            // MSPrimitivesPipelineStatisticIncludesCulledPrimitives（+0，TRI_STATE）與 RelaxedFormatCastingSupported（+8）維持 FALSE。
            case 41:if(!zero(12))return finish(invalid);store(data+4,32,1);return finish(ok);
            // OPTIONS7：MS／AS 與 sampler feedback 各自判定，不以功能層級診斷開關開啟。
            case 32:if(!zero(8))return finish(invalid);if(device.mesh_support!=NativeGraphics::MeshSupport::None)store(data,32,10);return finish(ok);
            // OPTIONS9（37）：+8 AtomicInt64OnTypedResourceSupported（R32G32_UINT／uint64_t 的類型化 UAV 與原始緩衝區）。
            // 群組共用記憶體的 64 位元原子（+12）與 mesh 相關欄位維持 FALSE。
            case 37:if(!zero(24))return finish(invalid);if(native.graphics_atomic64_supported() && d3d12_atomic64_enabled())store(data+8,32,1);return finish(ok);
            case 42:if(!zero(24))return finish(invalid);return finish(ok);
            // OPTIONS14～18：查詢本身可用；目前命令列表沒有獨立正反面 stencil、
            // 動態 depth bias／strip cut、手動寫入追蹤及 render pass 契約，GPU_UPLOAD
            // heap 也尚未提供。明確回報 FALSE，讓呼叫端依實際能力選擇既有路徑。
            case 43:if(!zero(12))return finish(invalid);return finish(ok);
            case 44:case 45:case 46:if(!zero(8))return finish(invalid);return finish(ok);
            case 47:if(!zero(4))return finish(invalid);return finish(ok);
            // OPTIONS19（48）：無輸出時的取樣數只有 1、描述元堆積上限（取樣器 2048、檢視 1,000,000，同 Tier 3）；
            // 其餘選用能力（尺寸不符的輸出、RASTERIZER_DESC2、窄四邊形線、點取樣 mip 的各向異性、計算專用自訂 heap）回報 FALSE。
            case 48:if(!zero(40))return finish(invalid);store(data+4,32,1);store(data+24,32,2048);store(data+28,32,2048);store(data+32,32,1000000);return finish(ok);
            // D3D12_FEATURE_DATA_TIGHT_ALIGNMENT：目前資源配置採 64 KiB 對齊。
            case 54:if(!zero(4))return finish(invalid);return finish(ok);
            // 單一節點裝置（GetNodeCount＝1）：帶 NodeIndex 的查詢只接受節點 0。
            // PROTECTED_RESOURCE_SESSION_SUPPORT（10）：沒有受保護資源工作階段，Support＝NONE；
            // SERIALIZATION（24）：HeapSerializationTier 0（heap 不可序列化）；
            // PROTECTED_RESOURCE_SESSION_TYPE_COUNT（33）：0 種；TYPES（34）的 Count 須與之相同（0）。
            case 10:case 24:case 33:if(size!=8 || load(data,32))return finish(invalid);store(data+4,32,0);return finish(ok);
            case 34:if(size!=16 || load(data,32) || load(data+4,32))return finish(invalid);return finish(ok);
            // CROSS_NODE（25）：單一節點沒有跨節點共用（tier NOT_SUPPORTED、無跨節點原子）。
            // OPTIONS20（49）：ComputeOnlyWriteWatch FALSE、RecreateAtTier NOT_SUPPORTED。
            case 25:case 49:if(!zero(8))return finish(invalid);return finish(ok);
            // QUERY_META_COMMAND（31）：裝置不提供中繼命令（列舉為 0 項），任何 CommandId 都是無效參數。
            case 31:return finish(invalid);
            // PREDICATION（50）與 HARDWARE_COPY（52）的選用能力回報 FALSE。
            case 50:case 52:if(!zero(4))return finish(invalid);return finish(ok);
            // PLACED_RESOURCE_SUPPORT_INFO（51）：{Format, Dimension, HEAP_PROPERTIES(20), Supported}。緩衝區可放在
            // DEFAULT／UPLOAD／READBACK／CUSTOM；貼圖只放在 DEFAULT 或 CUSTOM（沒有 GPU_UPLOAD heap，見 OPTIONS16）。
            case 51:{if(size!=32)return finish(invalid);const auto dimension=load(data+4,32),type=load(data+8,32);
                const bool buffer=dimension==1;store(data+28,32,(type==1 || type==4 || (buffer && (type==2 || type==3)))?1:0);return finish(ok);}
            // OPTIONS21（53）：WorkGraphsTier NOT_SUPPORTED；ExecuteIndirectTier 1.0（10，命令簽章與 ExecuteIndirect 已支援）；
            // SampleCmpGradientAndBias 與 ExtendedCommandInfo 回報 FALSE。
            case 53:if(!zero(16))return finish(invalid);store(data+4,32,10);return finish(ok);
            default:report("CheckFeatureSupport("+std::to_string(feature)+")");return finish(invalid);
            }
        }
        if(member=="CreateCommandQueue" || member=="CreateCommandQueue1"){
            // CreateCommandQueue1 多一個 CreatorID（工具用的建立者識別，不影響佇列行為），介面 ID 與輸出順延一格。
            const unsigned shift=member=="CreateCommandQueue1"?1:0;const auto out=arg(3+shift);
            if(!arg(1))return finish(invalid);const auto type=static_cast<std::uint32_t>(load(arg(1),32));if(type>3 && type!=7)return finish(invalid);
            if(!out)return finish(false_ok);
            const auto queue=create(Kind::Queue,self);bridge.queues[queue]=type;return finish(give(queue,arg(2+shift),out));
        }
        if(member=="SetEventOnMultipleFenceCompletion"){
            // (fences, values, count, flags, event)：flags 0＝全部達成、1＝任一達成；事件為 NULL 時停駐呼叫執行緒直到達成。
            const auto count=u32(3),flags=u32(4);if(!count || count>65536 || !arg(1) || !arg(2) || flags>1)return finish(invalid);
            poll_gpu_signals(memory,d3d12_unlocked_call());
            std::vector<std::pair<std::uint64_t,D3D12State::Fence*>> pending;
            for(std::uint32_t i=0;i<count;++i){
                const auto item=bridge.fences.find(load(arg(1)+std::uint64_t{i}*8,64));if(item==bridge.fences.end())return finish(invalid);
                const auto value=load(arg(2)+std::uint64_t{i}*8,64);
                if(item->second->value.load(std::memory_order_acquire)<value)pending.emplace_back(value,item->second.get());
            }
            const bool reached=flags?pending.size()<count:pending.empty();auto handle=arg(5);
            if(handle){
                const auto event=runtime_.wait_objects.find(handle);
                if(event==runtime_.wait_objects.end() || event->second.kind!=WaitObject::Kind::Event)return finish(invalid);
                if(!(event->second.access&2U))return finish(0x80070005U);
                if(reached){event->second.set_signal(true);return finish(ok);}
            }else{
                if(reached)return finish(ok);
                if(runtime_.wait_objects.size()>=process_handle_limit)return finish(no_memory);
                handle=runtime_.allocate_wait_handle();WaitObject event;event.kind=WaitObject::Kind::Event;event.maximum=1;runtime_.wait_objects.emplace(handle,std::move(event));
            }
            const auto group=std::make_shared<D3D12State::FenceGroup>();group->event=handle;group->remaining=flags?1U:static_cast<std::uint32_t>(pending.size());
            for(const auto& [value,fence]:pending)fence->groups.emplace_back(value,group);
            if(arg(5))return finish(ok);
            park_on_event(handle);return std::nullopt;
        }
        // 後端沒有背景著色器最佳化或剖析：任何模式都接受，沒有待完成的量測，事件立即設定。
        if(member=="SetBackgroundProcessingMode"){
            if(u32(1)>3 || u32(2)>3)return finish(invalid);
            if(arg(3)){
                const auto event=runtime_.wait_objects.find(arg(3));
                if(event==runtime_.wait_objects.end() || event->second.kind!=WaitObject::Kind::Event)return finish(invalid);
                event->second.set_signal(true);
            }
            if(arg(4))store(arg(4),32,0);
            return finish(ok);
        }
        // GetCustomHeapProperties：(回傳指標, 節點遮罩, 類型)。統一記憶體且快取一致：只有 L0；DEFAULT 對 CPU 不可見，UPLOAD／READBACK 為回寫。
        if(member=="GetCustomHeapProperties"){
            const auto type=u32(3);const auto node=u32(2)?u32(2):1U;if(!arg(1))return finish(0);
            store(arg(1),32,4);store(arg(1)+4,32,type==2 || type==3?3:1);store(arg(1)+8,32,1);store(arg(1)+12,32,node);store(arg(1)+16,32,node);return finish(arg(1));
        }
        // 裝置不提供中繼命令（列舉 0 項）：任何 CommandId 都是無效參數。
        if(member=="EnumerateMetaCommands"){if(!arg(1))return finish(invalid);store(arg(1),32,0);return finish(ok);}
        if(member=="EnumerateMetaCommandParameters")return finish(invalid);
        if(member=="CreateMetaCommand"){if(arg(6))store(arg(6),64,0);return finish(invalid);}
        // 光線追蹤不支援（OPTIONS5 的 tier 0）：序列化加速結構一律回 UNSUPPORTED_TYPE；預建資訊填 0，與原生在不支援時相同。
        if(member=="CheckDriverMatchingIdentifier")return finish(1);
        if(member=="GetRaytracingAccelerationStructurePrebuildInfo"){if(arg(2))for(unsigned i=0;i<3;++i)store(arg(2)+i*8ULL,64,0);return finish(0);}
        if(member=="CreateCommandAllocator"){if(!arg(3))return finish(false_ok);return finish(give(create(Kind::Allocator,self),arg(2),arg(3)));}
        if(member=="CreateCommandList" || member=="CreateCommandList1"){
            const bool closed=member=="CreateCommandList1";const auto out=arg(closed?5:6),riid=arg(closed?4:5);
            if(!out)return finish(false_ok);
            const auto list=create(Kind::List,self);D3D12State::List record;record.type=u32(2);record.allocator=closed?0:arg(3);record.open=!closed;
            if(!closed && arg(4))record.commands.push_back({"SetPipelineState",{arg(4)},{},{}});
            if(bridge.guest_root_recording){
                while(bridge.free_recording_count){
                    const auto buffer=bridge.free_recordings[--bridge.free_recording_count];
                    static constexpr std::array<std::uint8_t,root_buffer_bytes> zero{};
                    try{memory.write(GuestAddress{buffer},zero);record.root_buffer=buffer;break;}
                    catch(const MemoryFault&){(void)free_heap(memory,buffer,state);}
                }
                if(!record.root_buffer)record.root_buffer=allocate_heap(memory,root_buffer_bytes);
                if(record.root_buffer){
                    store(record.root_buffer,32,closed?root_buffer_capacity:0);
                    store(list+X64ARM_D3D12_LIST_ROOT_BUFFER,64,record.root_buffer);
                }
            }
            bridge.lists[list]=std::move(record);return finish(give(list,riid,out));
        }
        // 共用控制代碼（同一程序內）：控制代碼持有物件的一份參照，開啟時回傳同一物件。D3D12 裝置在每張顯示卡上本來就是單一物件，
        // 因此不同裝置指標也視為同一張顯示卡。只有以 SHARED 旗標建立的 fence、堆積與 committed 資源可以共用，存取權必須是 GENERIC_ALL。
        // 其他程序開啟、以及 D3D11 裝置開啟仍未支援（回 E_INVALIDARG）。
        if(member=="CreateSharedHandle"){
            if(!arg(5))return finish(invalid);
            store(arg(5),64,0);
            if(!bridge.shareable.contains(arg(1)) || u32(3)!=0x10000000U)return finish(invalid);
            const auto name=arg(4)?read_utf16(memory,GuestAddress{arg(4)}):std::u16string{};
            if(arg(4))if(const auto existing=bridge.named_shares.find(name);existing!=bridge.named_shares.end() && !existing->second.expired())return finish(0x887a002cU); // DXGI_ERROR_NAME_ALREADY_EXISTS
            const bool sync=bridge.objects.at(arg(1)).kind==Kind::Fence;
            if(!d3d12_adjust_references(memory,arg(1),true))return finish(invalid);
            const auto share=std::make_shared<D3D12State::Share>(arg(1),sync,bridge.share_releases);
            const auto created=create_graphics_share(memory,arg(2),share,sync,arg(5));
            if(created==ok && arg(4)){std::erase_if(bridge.named_shares,[](const auto& item){return item.second.expired();});bridge.named_shares[name]=share;}
            return finish(created);
        }
        if(member=="OpenSharedHandle"){
            if(arg(3))store(arg(3),64,0);
            const auto share=std::static_pointer_cast<D3D12State::Share>(graphics_share(arg(1)));
            if(!share)return finish(invalid);
            return finish(arg(3)?query(share->object,arg(2),arg(3)):false_ok);
        }
        if(member=="OpenSharedHandleByName"){
            if(!arg(3))return finish(invalid);
            store(arg(3),64,0);
            if(!arg(1) || u32(2)!=0x10000000U)return finish(invalid);
            const auto found_share=bridge.named_shares.find(read_utf16(memory,GuestAddress{arg(1)}));
            const auto share=found_share==bridge.named_shares.end()?nullptr:found_share->second.lock();
            if(!share)return finish(0x80070002U);
            return finish(create_graphics_share(memory,0,share,share->sync,arg(3)));
        }
        if(member=="CreateFence"){
            if(!arg(4))return finish(false_ok);
            const auto fence=create(Kind::Fence,self);auto data=std::make_shared<D3D12State::Fence>();data->value.store(arg(1),std::memory_order_relaxed);
            data->flags=u32(2);if(data->flags&1U)bridge.shareable.insert(fence);
            bridge.fences.emplace(fence,std::move(data));return finish(give(fence,arg(3),arg(4)));
        }
        if(member=="CreateDescriptorHeap"){
            if(!arg(1))return finish(invalid);
            D3D12State::Heap heap;heap.type=static_cast<std::uint32_t>(load(arg(1),32));heap.count=static_cast<std::uint32_t>(load(arg(1)+4,32));heap.visible=(load(arg(1)+8,32)&1)!=0;
            if(heap.type>3 || !heap.count || heap.count>1000000)return finish(invalid);
            if(!arg(3))return finish(false_ok);
            const auto span=(std::uint64_t{heap.count}*descriptor_size+descriptor_page_mask)&~descriptor_page_mask;
            if(heap.type==0 && detail::d3d12_descriptor_lowering_enabled() &&
               guest_thread_routine("D3D12DeviceCreateConstantBufferView").value){
                if(!bridge.descriptor_arena_address){
                    if(auto pages=d3d12_host_pages(descriptor_arena_bytes)){
                        bridge.descriptor_arena_address=map_host_memory(memory,pages,
                            {static_cast<std::uint8_t*>(pages.get()),descriptor_arena_bytes});
                        if(bridge.descriptor_arena_address)bridge.descriptor_arena=std::move(pages);
                    }
                }
                const auto offset=bridge.next_guest_descriptor-descriptor_arena_handle;
                if(bridge.descriptor_arena_address && span<=descriptor_arena_handles-offset){
                    heap.cpu=bridge.next_guest_descriptor;bridge.next_guest_descriptor+=span;
                    auto* const slots=static_cast<std::uint64_t*>(bridge.descriptor_arena.get())+offset/descriptor_size;
                    std::uninitialized_fill_n(slots,heap.count,std::uint64_t{0});
                    heap.descriptor_words={slots,heap.count};
                }
            }
            if(!heap.cpu){heap.cpu=bridge.next_descriptor;bridge.next_descriptor+=span;}
            if(heap.visible){heap.gpu=bridge.next_descriptor;bridge.next_descriptor+=span;}
            heap.descriptors=D3D12State::ZeroPageArray<Descriptor>(heap.count);
            if(heap.type==0 && heap.descriptor_words.empty() && d3d12_descriptor_words()){
                heap.local_descriptor_words.assign(heap.count,descriptor_empty);
                heap.descriptor_words=heap.local_descriptor_words;
            }
            if(!heap.visible && d3d12_descriptor_source_cache())heap.source_generations.resize(heap.count);
            if(heap.visible && (heap.type==0 || heap.type==1)){
                if(heap.type==0 && d3d12_mirror_direct())heap.direct=std::make_shared<D3D12State::MirrorBytes>();
                heap.dirty.assign(heap.count,D3D12State::SlotStates::pending);heap.dirty_chunks.assign((heap.count+63U)/64U,~std::uint64_t{0});
                if(heap.count%64U)heap.dirty_chunks.back()=(std::uint64_t{1}<<(heap.count%64U))-1U;
                heap.dirty_summary.assign((heap.dirty_chunks.size()+63U)/64U,~std::uint64_t{0});
                if(heap.dirty_chunks.size()%64U)heap.dirty_summary.back()=(std::uint64_t{1}<<(heap.dirty_chunks.size()%64U))-1U;
                heap.any_dirty=true;}
            const auto object=create(Kind::DescriptorHeap,self);
            store(object+8,64,heap.cpu);store(object+16,64,heap.gpu); // 客體常式讀取的堆積起點。
            auto& created=bridge.heaps.try_emplace(object,std::move(heap)).first->second;
            bridge.descriptor_ranges.emplace(created.cpu,&created);
            if(created.gpu)bridge.descriptor_ranges.emplace(created.gpu,&created);
            const auto result=give(object,arg(2),arg(3));
            if(result==ok && created.cpu-descriptor_arena_handle<descriptor_arena_handles){
                store(self+X64ARM_D3D12_DESCRIPTOR_DEVICE_ARENA,64,bridge.descriptor_arena_address);
                std::ranges::fill(created.descriptor_words,descriptor_empty);
            }
            return finish(result);
        }
        if(member=="CreateRootSignature"){
            if(!arg(2) || !arg(3))return finish(invalid);
            const auto data=bytes(arg(2),static_cast<std::size_t>(std::min<std::uint64_t>(arg(3),16U*1024U*1024U)));
            vkd3d_shader_code code{data.data(),data.size()};vkd3d_shader_versioned_root_signature_desc parsed{},converted{};char* messages=nullptr;
            if(vkd3d_shader_parse_root_signature(&code,&parsed,&messages)<0){vkd3d_shader_free_messages(messages);return finish(invalid);}
            vkd3d_shader_free_messages(messages);
            const auto* desc=&parsed;if(parsed.version!=VKD3D_SHADER_ROOT_SIGNATURE_VERSION_1_1){if(vkd3d_shader_convert_root_signature(&converted,VKD3D_SHADER_ROOT_SIGNATURE_VERSION_1_1,&parsed)<0){vkd3d_shader_free_root_signature(&parsed);return finish(invalid);}desc=&converted;}
            D3D12State::RootSignature root;
            root.allow_stream_output=(desc->u.v_1_1.flags&VKD3D_SHADER_ROOT_SIGNATURE_FLAG_ALLOW_STREAM_OUTPUT)!=0;
            for(unsigned i=0;i<desc->u.v_1_1.parameter_count;++i){
                const auto& p=desc->u.v_1_1.parameters[i];D3D12State::Parameter parameter;parameter.type=p.parameter_type;parameter.visibility=static_cast<std::uint32_t>(p.shader_visibility);
                if(p.parameter_type==VKD3D_SHADER_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE){
                    std::uint32_t offset=0;
                    for(unsigned j=0;j<p.u.descriptor_table.descriptor_range_count;++j){
                        const auto& r=p.u.descriptor_table.descriptor_ranges[j];
                        if(r.descriptor_table_offset!=0xffffffffU)offset=r.descriptor_table_offset;
                        parameter.ranges.push_back({static_cast<std::uint32_t>(r.range_type),r.descriptor_count,r.base_shader_register,r.register_space,offset});
                        if(r.descriptor_count!=~0U)offset+=r.descriptor_count;
                    }
                }else if(p.parameter_type==VKD3D_SHADER_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS){parameter.reg=p.u.constants.shader_register;parameter.space=p.u.constants.register_space;parameter.values=p.u.constants.value_count;}
                else {parameter.reg=p.u.descriptor.shader_register;parameter.space=p.u.descriptor.register_space;}
                root.parameters.push_back(std::move(parameter));
            }
            for(unsigned i=0;i<desc->u.v_1_1.static_sampler_count;++i){
                const auto& s=desc->u.v_1_1.static_samplers[i];std::vector<std::uint8_t> sampler(52);
                const auto put=[&](unsigned at,std::uint32_t value){std::memcpy(sampler.data()+at,&value,4);};
                put(0,s.filter);put(4,s.address_u);put(8,s.address_v);put(12,s.address_w);put(16,std::bit_cast<std::uint32_t>(s.mip_lod_bias));put(20,s.max_anisotropy);put(24,s.comparison_func);
                const float border=s.border_colour==VKD3D_SHADER_STATIC_BORDER_COLOUR_TRANSPARENT_BLACK?0.0F:s.border_colour==VKD3D_SHADER_STATIC_BORDER_COLOUR_OPAQUE_BLACK?0.0F:1.0F;
                const float alpha=s.border_colour==VKD3D_SHADER_STATIC_BORDER_COLOUR_TRANSPARENT_BLACK?0.0F:1.0F;
                put(28,std::bit_cast<std::uint32_t>(border));put(32,std::bit_cast<std::uint32_t>(border));put(36,std::bit_cast<std::uint32_t>(border));put(40,std::bit_cast<std::uint32_t>(alpha));
                put(44,std::bit_cast<std::uint32_t>(s.min_lod));put(48,std::bit_cast<std::uint32_t>(s.max_lod));
                root.samplers.push_back({s.shader_register,static_cast<std::uint32_t>(s.shader_visibility),native.graphics_sampler(sampler),s.register_space,{}});
                std::memcpy(root.samplers.back().desc.data(),sampler.data(),52);
            }
            vkd3d_shader_free_root_signature(&parsed);if(desc==&converted)vkd3d_shader_free_root_signature(&converted);
            if(!arg(5))return finish(false_ok);
            const auto object=create(Kind::RootSignature,self);
            if(static const char* const space_text=std::getenv("X64ARM_TRACE_D3D12_BIND_SPACE");space_text){
                const auto space=std::strtoull(space_text,nullptr,0);
                for(std::uint32_t i=0;i<root.parameters.size();++i){const auto& p=root.parameters[i];
                    for(const auto& r:p.ranges)if(r.space==space)
                        std::fprintf(stderr,"d3d12_root object=%llx parameter=%u visibility=%u range_type=%u range_count=%u range_base=%u range_space=%u range_offset=%u\n",
                            static_cast<unsigned long long>(object),i,p.visibility,r.type,r.count,r.base,r.space,r.offset);
                }
            }
            static std::atomic<std::uint64_t> root_serial{0};root.serial=root_serial.fetch_add(1,std::memory_order_relaxed)+1;
            bridge.roots[object]=std::move(root);return finish(give(object,arg(4),arg(5)));
        }
        // D3D12_GRAPHICS_PIPELINE_STATE_DESC（x64，656 bytes）轉為共用後端的 D3D11 狀態格式。desc 是宿主端複本，
        // 著色器與輸入配置的指標仍指向客體記憶體；CreateGraphicsPipelineState 與 CreatePipelineState（子物件串流）共用。
        std::string pipeline_error; // 最近一次建立失敗的原因（供診斷輸出）。
        // PSO 著色器背景翻譯：尚未翻譯的階段交給背景佇列（graphics_shader_prefetch，與 D3D11 建立著色器共用），放開圖形鎖、
        // 讓呼叫的客體執行緒等待（ShaderRetry），翻譯完成後整個建立呼叫重新執行並命中快取。原本在協調者完整路徑、持圖形鎖同步翻譯，
        // 新區域一次建立數百個 PSO 時所有 D3D12 服務與繪圖提交都停住（巫師三第一次進諾維格瑞 12～35 秒凍結）。
        // 等待條件與 D3D11 相同（常駐 AOT 多 vCPU、非呈現執行緒、非 worker／本地路徑）；{階段, 位址, 長度}。X64ARM_D3D12_SHADER_ASYNC=0 關閉。
        // 呼叫執行緒已在 worker 上取回的著色器（見 pipeline_shader_prepare.hpp）：不必再預取，建立時核對內容後直接使用。
        const bool creates_pipeline=member=="CreateGraphicsPipelineState" || member=="CreateComputePipelineState" || member=="CreatePipelineState";
        const auto prepared=creates_pipeline && call?pipeline_shader_prepare::take(this,state.gs_base):pipeline_shader_prepare::Items{};
        const auto native_shader=[&](std::uint32_t stage,const std::vector<std::uint8_t>& code){
            auto shader=pipeline_shader_prepare::find(prepared,stage,code);return shader?shader:native.graphics_shader(stage,code);};
        const auto shaders_pending=[&](std::initializer_list<std::array<std::uint64_t,3>> stages)->bool{
            static const bool enabled=[]{const char* value=std::getenv("X64ARM_D3D12_SHADER_ASYNC");return !value || std::string_view(value)!="0";}();
            if(!enabled || submit_job || !call || d3d12_worker_context() || (!d3d12_local_call_flag() && resident_execution_depth_==0) || runtime_.processor_count<=1 ||
               threads_.items.size()<=1 || graphics_local() || graphics_coordinator_local() || threads_.current==present_thread_)return false;
            std::uint64_t pending=0;
            for(const auto& [stage,code,size]:stages){
                if(!code || !size || size>16U*1024U*1024U || pipeline_shader_prepare::covers(prepared,stage,code,size))continue;
                // 預取只是提前翻譯：位元組碼讀不到時略過該階段，由後面的建立流程照原本的順序驗證與回報。
                //（例：HS／DS 不成對的描述在驗證階段就回 E_INVALIDARG，不會讀取著色器；指標此時可能已指向釋放的記憶體。）
                std::vector<std::uint8_t> blob;
                try{blob=bytes(code,static_cast<std::size_t>(size));}catch(const MemoryFault&){continue;}
                if(const auto ticket=device.native->graphics_shader_prefetch(static_cast<std::uint32_t>(stage),blob,mapping_wake(),true);ticket && !pending)pending=ticket;
            }
            if(!pending)return false;
            // 由 PipelineLibrary.Load* 轉呼叫時，停駐或交回完整路徑前先還原原本的參數暫存器：重試會再次進入 Load*。
            if(auto* const saved=d3d12_forward_registers()){state.reg(Gpr::Rcx)=(*saved)[0];state.reg(Gpr::Rdx)=(*saved)[1];state.reg(Gpr::R8)=(*saved)[2];state.reg(Gpr::R9)=(*saved)[3];}
            // 協調者本地路徑不能等待：交回完整路徑（尚未改動任何狀態），由那裡停駐呼叫者。
            if(d3d12_local_call_flag())throw D3D12ShaderPending{};
            if(graphics_guard.owns_lock())graphics_guard.unlock();
            auto& waiter=threads_.items.at(threads_.current);waiter.status=ThreadStatus::Waiting;waiter.wait={};waiter.wait.kind=ThreadWaitKind::ShaderRetry;
            waiter.wait.deadline=runtime_.clock_ticks+UINT64_C(300000000); // 30 秒保底，到期仍未完成就再等一輪
            shader_waits_[threads_.current]={device.native,pending};record_diagnostic("d3d12_shader_wait");
            schedule(state,memory);return true;
        };
        const auto graphics_shaders_pending=[&](const std::vector<std::uint8_t>& desc){
            const auto quad=[&](std::size_t at){std::uint64_t value;std::memcpy(&value,desc.data()+at,8);return value;};
            return shaders_pending({{0,quad(8),quad(16)},{1,quad(24),quad(32)},{4,quad(40),quad(48)},{3,quad(56),quad(64)},{2,quad(72),quad(80)}});
        };
        std::array<std::uint64_t,4> pipeline_mesh{}; // CreatePipelineState 的 AS 位址、長度與 MS 位址、長度；其他建立路徑為 0。
        // 離散取樣器超出後端每階段 16 個槽位（例：UE5 SM6 的材質取樣器加上 space 1000 的六個靜態取樣器）時，
        // 以根簽章對該階段可見的靜態取樣器在著色器內建成常數取樣器重新轉譯；靜態取樣器不可變，語義相同。其他失敗照常丟出。
        const auto stage_shader=[&](std::uint32_t stage,const std::vector<std::uint8_t>& code,std::uint64_t root)->std::shared_ptr<GraphicsShader>{
            try{return native_shader(stage,code);}
            catch(const std::invalid_argument& error){
                if(std::string_view(error.what()).find("取樣器 超出槽位")==std::string_view::npos)throw;
                const auto signature=bridge.roots.find(root);if(signature==bridge.roots.end())throw;
                // 階段 → D3D12_SHADER_VISIBILITY：VS 1、HS 2、DS 3、GS 4、PS 5、AS 6、MS 7；CS 不分可見度。
                const std::uint32_t visibility=stage==0?1U:stage==1?5U:stage==2?4U:stage==3?2U:stage==4?3U:stage==7?7U:stage==8?6U:0U;
                std::vector<GraphicsStaticSampler> statics;
                for(const auto& sampler:signature->second.samplers)if(!sampler.visibility || !visibility || sampler.visibility==visibility)
                    statics.push_back({sampler.space,sampler.reg,sampler.desc});
                if(statics.empty())throw;
                return native.graphics_shader_static_samplers(stage,code,statics);
            }
        };
        const auto create_graphics_pipeline=[&](const std::vector<std::uint8_t>& desc,std::uint64_t riid,std::uint64_t out)->std::uint32_t{
            const auto word=[&](std::size_t at){std::uint32_t value;std::memcpy(&value,desc.data()+at,4);return value;};
            const auto quad=[&](std::size_t at){std::uint64_t value;std::memcpy(&value,desc.data()+at,8);return value;};
            // DS（40）與 HS（56）要成對。
            // 串流輸出以條目數判定（NumEntries 為 0 時宣告指標可為任意值）。
            const bool streaming=word(96)!=0;
            const bool mesh=pipeline_mesh[2] && pipeline_mesh[3];
            // mesh 管線不可帶 VS／GS／HS／DS 與串流輸出（D3D12 規則）。
            if(mesh && (quad(8) || quad(40) || quad(56) || quad(72) || streaming)){pipeline_error="mesh 管線帶有頂點處理階段";return invalid;}
            if((!mesh && (!quad(8) || !quad(16))) || (quad(40) && quad(48))!=(quad(56) && quad(64))){
                pipeline_error=!quad(8) || !quad(16)?"缺少頂點著色器":"外殼／域著色器不成對";return invalid;}
            D3D12State::Pipeline pipeline;pipeline.root=quad(0);
            static std::atomic<std::uint64_t> pipeline_serials{0};pipeline.serial=pipeline_serials.fetch_add(1,std::memory_order_relaxed)+1;
            try{
                if(mesh){
                    pipeline.mesh=stage_shader(7,bytes(pipeline_mesh[2],static_cast<std::size_t>(std::min<std::uint64_t>(pipeline_mesh[3],16U*1024U*1024U))),pipeline.root);
                    if(pipeline_mesh[0] && pipeline_mesh[1])
                        pipeline.amplification=stage_shader(8,bytes(pipeline_mesh[0],static_cast<std::size_t>(std::min<std::uint64_t>(pipeline_mesh[1],16U*1024U*1024U))),pipeline.root);
                }else
                pipeline.shader=stage_shader(0,bytes(quad(8),static_cast<std::size_t>(std::min<std::uint64_t>(quad(16),16U*1024U*1024U))),pipeline.root);
                if(quad(24) && quad(32))pipeline.pixel=stage_shader(1,bytes(quad(24),static_cast<std::size_t>(std::min<std::uint64_t>(quad(32),16U*1024U*1024U))),pipeline.root);
                // 與 D3D11 共用後端的 GS、HS、DS 階段（GraphicsDraw::stages 的 2、3、4）。
                if(streaming){
                    const auto root=bridge.roots.find(pipeline.root);
                    if(root==bridge.roots.end() || !root->second.allow_stream_output)
                        throw std::invalid_argument("串流輸出需要允許 SO 的根簽章");
                    if(!quad(88) || word(96)>64 || word(112)>4 || (word(112) && !quad(104)))
                        throw std::invalid_argument("串流輸出宣告陣列不合法");
                    const bool gs=quad(72) && quad(80);
                    if(!gs && quad(40))throw std::invalid_argument("尚未提供域著色器的串流輸出");
                    const auto bytecode=bytes(quad(gs?72:8),static_cast<std::size_t>(std::min<std::uint64_t>(quad(gs?80:16),16U*1024U*1024U)));
                    auto shader=native.graphics_shader_private(gs?2:0,bytecode);
                    for(unsigned i=0;i<word(96);++i){
                        const auto entry=quad(88)+24*i;
                        GraphicsStreamElement e;
                        e.stream=static_cast<unsigned>(load(entry,32));e.index=static_cast<unsigned>(load(entry+16,32));
                        e.first=static_cast<unsigned>(load(entry+20,8));e.count=static_cast<unsigned>(load(entry+21,8));e.slot=static_cast<unsigned>(load(entry+22,8));
                        if(const auto name=load(entry+8,64)){
                            for(unsigned j=0;j<256;++j){
                                const auto c=static_cast<char>(load(name+j,8));if(!c)break;
                                e.semantic.push_back(c);
                            }
                            if(e.semantic.empty() || e.semantic.size()==256)throw std::invalid_argument("SO semantic 不合法");
                        }
                        shader->stream_output.push_back(std::move(e));
                    }
                    for(unsigned i=0;i<word(112);++i)shader->stream_strides[i]=static_cast<unsigned>(load(quad(104)+4*i,32));
                    shader->rasterized_stream=word(116);
                    stream_output::validate(*shader,dxbc::Reflection(bytecode));
                    pipeline.geometry=std::move(shader);
                }else if(quad(72) && quad(80))pipeline.geometry=native_shader(2,bytes(quad(72),static_cast<std::size_t>(std::min<std::uint64_t>(quad(80),16U*1024U*1024U))));
                // 診斷（預設關閉）：X64ARM_D3D12_TESSELLATION_PSO_PROBE=1 時，HS／DS 轉譯失敗不讓 PSO 建立失敗，只記錄並留下沒有細分階段的管線，
                // 用來觀察程式在該 PSO 之後還缺什麼。這不是細分支援：使用這條管線的繪製仍會在後端回報錯誤，不可作為預設或驗收依據。
                static const bool tessellation_probe=[] {const auto* value=std::getenv("X64ARM_D3D12_TESSELLATION_PSO_PROBE");return value && std::string_view(value)=="1";}();
                try{
                    if(quad(56) && quad(64))pipeline.hull=native_shader(3,bytes(quad(56),static_cast<std::size_t>(std::min<std::uint64_t>(quad(64),16U*1024U*1024U))));
                    if(quad(40) && quad(48))pipeline.domain=native_shader(4,bytes(quad(40),static_cast<std::size_t>(std::min<std::uint64_t>(quad(48),16U*1024U*1024U))));
                }catch(const std::exception& error){
                    if(!tessellation_probe)throw;
                    pipeline.hull.reset();pipeline.domain.reset();
                    std::fprintf(stderr,"[d3d12] 細分 PSO 探測：略過 HS／DS（%s）\n",error.what());
                }
            }catch(const std::exception& error){pipeline_error=error.what();trace("[d3d12] CreateGraphicsPipelineState 失敗：%s\n",error.what());runtime_.module_events.push_back(std::string("d3d12_note=CreateGraphicsPipelineState 失敗：")+error.what());return invalid;}
            // D3D12 render target blend（40 bytes）→ D3D11（32 bytes）。
            pipeline.blend.assign(8+8*32,0);std::memcpy(pipeline.blend.data(),desc.data()+120,8);
            for(unsigned i=0;i<8;++i){const auto from=128+i*40,to=8+i*32;std::memcpy(pipeline.blend.data()+to,desc.data()+from,4);std::memcpy(pipeline.blend.data()+to+4,desc.data()+from+8,24);pipeline.blend[to+28]=desc[from+36];}
            pipeline.sample_mask=word(448);
            // D3D12 rasterizer：ScissorEnable 固定開啟，其後為多重取樣與反鋸齒線。
            pipeline.raster.assign(40,0);std::memcpy(pipeline.raster.data(),desc.data()+452,28);const std::uint32_t scissor=1;std::memcpy(pipeline.raster.data()+28,&scissor,4);std::memcpy(pipeline.raster.data()+32,desc.data()+480,8);
            pipeline.depth.assign(desc.begin()+496,desc.begin()+548);
            std::map<std::uint32_t,std::uint32_t> append;
            for(std::uint32_t i=0;i<word(560);++i){
                const auto at=quad(552)+i*32;GraphicsElement element;element.semantic=[&]{std::string text;for(std::uint64_t n=load(at,64);text.size()<256;++n){const auto c=static_cast<char>(load(n,8));if(!c)break;text.push_back(c);}return text;}();
                element.index=static_cast<std::uint32_t>(load(at+8,32));element.format=static_cast<std::uint32_t>(load(at+12,32));element.slot=static_cast<std::uint32_t>(load(at+16,32));
                element.offset=static_cast<std::uint32_t>(load(at+20,32));element.classification=static_cast<std::uint32_t>(load(at+24,32));element.step=static_cast<std::uint32_t>(load(at+28,32));
                if(element.offset==UINT32_MAX)element.offset=append[element.slot];
                append[element.slot]=element.offset+std::max(1U,graphics_format_bytes(element.format));pipeline.layout.push_back(std::move(element));
            }
            if(!out)return false_ok;
            // 附件格式與狀態在這裡就已確定：先在背景建立原生管線，第一次繪製不必停下來編譯。
            if(const auto topology=word(572);!pipeline.geometry && !pipeline.hull && (mesh || (topology>=1 && topology<=3))){
                GraphicsPipelineWarm warm;warm.mesh=mesh;warm.vertex=mesh?pipeline.mesh:pipeline.shader;warm.pixel=pipeline.pixel;warm.amplification=pipeline.amplification;
                warm.layout=pipeline.layout;warm.blend=pipeline.blend;for(unsigned i=0;i<std::min(8U,word(576));++i)warm.targets[i]=word(580+4*i);
                warm.depth=word(612);warm.samples=std::max(1U,word(616));warm.quality=word(620);warm.topology=topology==3?4U:topology;warm.serial=pipeline.serial;
                native.graphics_warm_pipeline(std::move(warm));
            }
            const auto object=create(Kind::Pipeline,self);bridge.pipelines[object]=std::move(pipeline);return give(object,riid,out);
        };
        const auto create_compute_pipeline=[&](std::uint64_t root,std::uint64_t code,std::uint64_t size,std::uint64_t riid,std::uint64_t out)->std::uint32_t{
            if(!code || !size || size>16U*1024U*1024U)return invalid;
            std::shared_ptr<GraphicsShader> shader;
            try{shader=stage_shader(5,bytes(code,static_cast<std::size_t>(size)),root);}
            catch(const std::exception& error){
                trace("[d3d12] CreateComputePipelineState 失敗：%s\n",error.what());
                if(trace_graphics_errors)std::fprintf(stderr,"[d3d12] 運算管線建立失敗：%.600s\n",error.what());
                runtime_.module_events.push_back(std::string("d3d12_note=CreateComputePipelineState 失敗：")+error.what());return invalid;}
            if(!out)return false_ok;
            const auto object=create(Kind::Pipeline,self);D3D12State::Pipeline compute;compute.compute=true;compute.root=root;compute.shader=std::move(shader);bridge.pipelines[object]=std::move(compute);return give(object,riid,out);
        };
        if(member=="CreateGraphicsPipelineState"){
            if(!arg(1))return finish(invalid);
            const auto desc=bytes(arg(1),656);if(graphics_shaders_pending(desc))return std::nullopt;
            const auto result=create_graphics_pipeline(desc,arg(2),arg(3));
            if(trace_graphics_errors && result==invalid && !pipeline_error.empty())
                std::fprintf(stderr,"[d3d12] 圖形管線建立失敗：%s\n",pipeline_error.c_str());
            return finish(result);
        }
        if(member=="CreatePipelineState"){
            // ID3D12Device2::CreatePipelineState：D3D12_PIPELINE_STATE_STREAM_DESC{SizeInBytes, pPipelineStateSubobjectStream}。
            // 串流由子物件依序組成：4 bytes 型別，內層結構依自身對齊放置，整個子物件再對齊到指標大小（CD3DX12 的 alignas(void*)）。
            // 每種子物件至多一次；未給的狀態套用 D3D12 預設值，轉成圖形或運算管線描述後走同一條建立流程。
            if(!arg(1))return finish(invalid);
            const auto stream_size=load(arg(1),64),stream=load(arg(1)+8,64);
            if(!stream || !stream_size || stream_size>(UINT64_C(1)<<20))return finish(invalid);
            const auto data=bytes(stream,static_cast<std::size_t>(stream_size));
            // 診斷（X64ARM_TRACE_GRAPHICS_ERRORS=1）：拒絕時印出原因與已解析的子物件型別。
            std::string parsed_types;
            const auto reject=[&](const char* reason,std::uint32_t value){
                static std::atomic<unsigned> printed{0};
                if(trace_graphics_errors && printed.fetch_add(1,std::memory_order_relaxed)<24)
                    std::fprintf(stderr,"[d3d12] CreatePipelineState 拒絕：%s value=%u size=%llu types=%s detail=%.400s\n",reason,value,static_cast<unsigned long long>(stream_size),parsed_types.c_str(),pipeline_error.c_str());
                return finish(invalid);
            };
            constexpr auto kSpecial=pipeline_stream_special,kInvalid=pipeline_stream_invalid;const auto& layout=pipeline_stream_layout;
            std::vector<std::uint8_t> desc(656,0);
            const auto put32=[&](std::size_t at,std::uint32_t value){std::memcpy(desc.data()+at,&value,4);};
            // D3D12 預設：混合不啟用、寫入全部通道；取樣遮罩全開；實心、背面剔除、深度裁切；深度測試 LESS 並寫入；取樣 1×。
            for(unsigned i=0;i<8;++i){const auto rt=128+i*40;put32(rt+8,2);put32(rt+12,1);put32(rt+16,1);put32(rt+20,2);put32(rt+24,1);put32(rt+28,1);put32(rt+32,4);desc[rt+36]=0x0f;}
            put32(448,0xffffffffU);put32(452,3);put32(456,3);put32(452+24,1);
            put32(496,1);put32(500,1);put32(504,2);desc[512]=0xff;desc[513]=0xff;
            for(const std::size_t face:{516U,532U}){put32(face,1);put32(face+4,1);put32(face+8,1);put32(face+12,8);}
            put32(616,1);
            std::uint32_t seen=0;std::uint64_t compute_code=0,compute_size=0;std::array<std::uint64_t,2> mesh_code{},mesh_size{}; // [0]=AS、[1]=MS
            for(std::size_t at=0;at<data.size();){
                if(data.size()-at<4)return reject("串流尾端不足一個型別",static_cast<std::uint32_t>(at));
                std::uint32_t type;std::memcpy(&type,data.data()+at,4);
                if(type>=layout.size() || layout[type].offset==kInvalid)return reject("未定義的子物件型別",type);
                if(seen&(1U<<type))return reject("子物件重複",type);
                parsed_types+=std::to_string(type)+",";
                seen|=1U<<type;const auto& sub=layout[type];
                const auto inner=(at+4+sub.align-1)&~std::size_t{sub.align-1U};
                if(inner+sub.size>data.size())return reject("子物件超出串流",type);
                const auto* const src=data.data()+inner;
                const auto get32=[&](std::size_t offset){std::uint32_t value;std::memcpy(&value,src+offset,4);return value;};
                const auto get64=[&](std::size_t offset){std::uint64_t value;std::memcpy(&value,src+offset,8);return value;};
                if(sub.offset!=kSpecial)std::memcpy(desc.data()+sub.offset,src,sub.size);
                else switch(type){
                case 6:compute_code=get64(0);compute_size=get64(8);break;
                case 15:std::memcpy(desc.data()+580,src,32);std::memcpy(desc.data()+576,src+32,4);break; // RT 格式在前、數量在後；圖形描述相反。
                case 21:if(get32(52)){return reject("深度邊界測試",type);}std::memcpy(desc.data()+496,src,52);break;   // 深度邊界測試回報不支援（OPTIONS2）。
                case 22:if(get32(0)){return reject("視角實例化",get32(0));}break;                                        // 視角實例化回報 tier 0（OPTIONS3）。
                case 24:case 25:if(get64(0) && get64(8)){mesh_code[type-24]=get64(0);mesh_size[type-24]=get64(8);}break;           // mesh／amplification shader（OPTIONS7）。
                case 26:{
                    // DEPTH_STENCIL_DESC2：前後面各自的模板遮罩；未支援各自遮罩時兩面須相同。
                    if(get32(56) || src[32]!=src[52] || src[33]!=src[53])return reject("DEPTH_STENCIL2 深度邊界或前後遮罩不同",type);
                    std::memcpy(desc.data()+496,src,16);desc[512]=src[32];desc[513]=src[33];
                    std::memcpy(desc.data()+516,src+16,16);std::memcpy(desc.data()+532,src+36,16);break;
                }
                case 27:case 28:{
                    // RASTERIZER1／2 的 DepthBias 為浮點；2 以 LineRasterizationMode 取代多重取樣／反鋸齒線兩個布林。
                    float bias;std::memcpy(&bias,src+12,4);std::memcpy(desc.data()+452,src,12);
                    put32(452+12,static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(bias))));std::memcpy(desc.data()+452+16,src+16,12);
                    if(type==27)std::memcpy(desc.data()+452+28,src+28,16);
                    else{const auto line=get32(28);put32(452+28,line==2 || line==3?1U:0U);put32(452+32,line==1?1U:0U);std::memcpy(desc.data()+452+36,src+32,8);}
                    break;
                }
                case 29:report(std::string(symbol)+"(SERIALIZED_ROOT_SIGNATURE)");return finish(invalid);
                }
                at=(inner+sub.size+7)&~std::size_t{7};
            }
            // 依非空的著色器位元組碼判斷管線種類（D3D12 規則）：引擎常用同一個帶齊全部子物件的串流，未用的階段給空位元組碼。
            const auto has_shader=[&](std::size_t offset){std::uint64_t code,length;std::memcpy(&code,desc.data()+offset,8);std::memcpy(&length,desc.data()+offset+8,8);return code && length;};
            if(mesh_code[0] || mesh_code[1]){
                if(device.mesh_support==NativeGraphics::MeshSupport::None)return reject("裝置不支援網格著色器",25);
                if(!mesh_code[1])return reject("amplification shader 缺少 mesh shader",24);
                if(compute_code && compute_size)return reject("運算與網格著色器並存",6);
                // 先排除互斥的階段和輸入組裝器，避免讀取不應存在的頂點宣告或排入編譯工作。
                if(has_shader(8) || has_shader(40) || has_shader(56) || has_shader(72))return reject("網格管線帶有頂點處理階段",seen);
                std::uint32_t elements{};std::memcpy(&elements,desc.data()+560,sizeof elements);
                if(elements)return reject("網格管線帶有頂點輸入宣告",12);
                // 診斷（X64ARM_DUMP_DXBC_MESH=<目錄>）：保存 mesh 管線的 AS／MS／PS 容器，供離線轉譯（不連帶傾印其他著色器）。
                if(const char* directory=std::getenv("X64ARM_DUMP_DXBC_MESH");directory && *directory){
                    static std::atomic<std::uint64_t> sequence{};const auto serial=++sequence;
                    std::uint64_t ps_code,ps_size;std::memcpy(&ps_code,desc.data()+24,8);std::memcpy(&ps_size,desc.data()+32,8);
                    const std::array<std::tuple<const char*,std::uint64_t,std::uint64_t>,3> parts{{{"stage8",mesh_code[0],mesh_size[0]},{"stage7",mesh_code[1],mesh_size[1]},{"stage1",ps_code,ps_size}}}; // 階段編號同 graphics_shader
                    std::filesystem::create_directories(directory);
                    for(const auto& [part,part_code,part_size]:parts)if(part_code && part_size && part_size<=16U*1024U*1024U){
                        const auto contents=bytes(part_code,static_cast<std::size_t>(part_size));
                        std::ofstream output(std::filesystem::path(directory)/(std::to_string(getpid())+"-mesh"+std::to_string(serial)+"-"+part+".dxil"),std::ios::binary);
                        output.write(reinterpret_cast<const char*>(contents.data()),static_cast<std::streamsize>(contents.size()));
                    }
                }
                std::array<std::uint64_t,2> mesh_pixel{};std::memcpy(mesh_pixel.data(),desc.data()+24,16);
                if(shaders_pending({{8,mesh_code[0],mesh_size[0]},{7,mesh_code[1],mesh_size[1]},{1,mesh_pixel[0],mesh_pixel[1]}}))return std::nullopt;
                pipeline_mesh={mesh_code[0],mesh_size[0],mesh_code[1],mesh_size[1]};
                const auto result=create_graphics_pipeline(desc,arg(2),arg(3));pipeline_mesh={};
                if(result==invalid)return reject("mesh 管線建立失敗",0);
                return finish(result);
            }
            if(compute_code && compute_size){
                // 運算管線：圖形狀態子物件可出現但不使用；不可同時給圖形著色器。
                if(has_shader(8) || has_shader(24) || has_shader(40) || has_shader(56) || has_shader(72))return reject("運算與圖形著色器並存",seen);
                std::uint64_t root;std::memcpy(&root,desc.data(),8);
                if(shaders_pending({{5,compute_code,compute_size}}))return std::nullopt;
                const auto result=create_compute_pipeline(root,compute_code,compute_size,arg(2),arg(3));
                if(result==invalid)return reject("運算管線建立失敗",static_cast<std::uint32_t>(compute_size));
                return finish(result);
            }
            if(graphics_shaders_pending(desc))return std::nullopt;
            const auto result=create_graphics_pipeline(desc,arg(2),arg(3));
            if(result==invalid)return reject("圖形管線建立失敗",0);
            return finish(result);
        }
        if(member=="CreateRenderTargetView" || member=="CreateDepthStencilView"){
            const bool depth=member=="CreateDepthStencilView";auto write=write_descriptor(arg(3));if(!write)return finish(0);auto* const target=&write.value;
            const auto r=bridge.resources.find(arg(1));if(r==bridge.resources.end())return finish(0);
            auto viewed_gpu=[&]{const std::lock_guard lock(bridge.resource_lock(arg(1)));return r->second.gpu;}();if(!viewed_gpu)return finish(0);
            target->type=depth?D3D12State::Descriptor::Type::Depth:D3D12State::Descriptor::Type::Target;target->resource=arg(1);
            // 空描述＝整個資源：陣列取全部切片，3D 取全部 W 切片（mip 0）。
            const auto& viewed=r->second;GraphicsView v{std::move(viewed_gpu)};v.format=viewed.format;v.slices=std::max(1U,viewed.depth);
            if(arg(2)){
                const auto format=static_cast<std::uint32_t>(load(arg(2),32));if(format)v.format=format;const auto dimension=static_cast<std::uint32_t>(load(arg(2)+4,32));
                const auto base=depth?12U:8U;if(depth)v.flags=static_cast<std::uint32_t>(load(arg(2)+8,32))&3U;
                const auto field=[&](unsigned index){return static_cast<std::uint32_t>(load(arg(2)+base+index*4,32));};
                // RTV：1D=2、1D 陣列=3、2D=4、2D 陣列=5、MS=6、MS 陣列=7、3D=8；DSV：1D=1、1D 陣列=2、2D=3、2D 陣列=4、MS=5、MS 陣列=6。
                const unsigned view_kind=depth?dimension+1:dimension;v.slice=0;v.slices=1;
                if(view_kind==2 || view_kind==4)v.level=field(0);
                else if(view_kind==3 || view_kind==5){v.level=field(0);v.slice=field(1);v.slices=field(2);}
                else if(view_kind==7){v.slice=field(0);v.slices=field(1);}
                else if(view_kind==8 && !depth){
                    v.level=field(0);v.slice=field(1);const auto planes=std::max(1U,viewed.depth>>std::min(v.level,31U));
                    v.slices=field(2)==UINT32_MAX?(v.slice<planes?planes-v.slice:0):field(2);
                }
                const auto total=viewed.dimension==4?std::max(1U,viewed.depth>>std::min(v.level,31U)):std::max(1U,viewed.depth);
                if(v.slices==UINT32_MAX)v.slices=v.slice<total?total-v.slice:0;
            }
            auto data=std::make_shared<D3D12State::DescriptorData>();data->view=std::move(v);target->data=std::move(data);return finish(0);
        }
        if(member=="CreateComputePipelineState"){
            if(!arg(1))return finish(invalid);
            if(shaders_pending({{5,load(arg(1)+8,64),load(arg(1)+16,64)}}))return std::nullopt;
            return finish(create_compute_pipeline(load(arg(1),64),load(arg(1)+8,64),load(arg(1)+16,64),arg(2),arg(3)));
        }
        // 建立資源：cpu_base 為 placed 緩衝在 CPU 可見堆積中的位址（0 表示自行配置）。
        // 零複製映射：配置宿主分頁並映入客體（配置粒度 64 KiB）；失敗回傳位址 0，呼叫端改用客體堆積後備。
        const auto map_host_pages=[&](std::uint64_t size)->std::tuple<std::uint64_t,std::shared_ptr<void>,std::span<std::uint8_t>>{
            if(!d3d12_zero_copy_enabled() || !size || size>(UINT64_C(1)<<31))return {};
            const auto rounded=static_cast<std::size_t>((size+0xffffU)&~UINT64_C(0xffff));auto pages=d3d12_host_pages(rounded);if(!pages)return {};
            const std::span<std::uint8_t> bytes(static_cast<std::uint8_t*>(pages.get()),rounded);
            const auto address=map_host_memory(memory,pages,bytes);if(trace_stats_uploads)++sync_reads[address?"zero_copy_maps":"zero_copy_map_failures"];if(!address)return {};
            return {address,std::move(pages),bytes};
        };
        // D3D12_RESOURCE_DESC → 後端資源描述：建立資源與 GetResourceAllocationInfo 共用，placed 配置的大小才會與實際建立一致。
        const auto graphics_desc=[](std::uint32_t dimension,std::uint64_t width,std::uint32_t height,std::uint32_t depth_or_layers,std::uint32_t levels,std::uint32_t format,std::uint32_t samples,std::uint32_t flags){
            GraphicsResourceDesc d;
            if(dimension==1){d.dimension=1;d.width=static_cast<std::uint32_t>(width);d.bind=0x0c|((flags&4)?0x80U:0U);return d;}
            if(!levels){levels=1;for(auto size=std::max<std::uint64_t>({width,height,dimension==4?depth_or_layers:1U});size>1;size>>=1)++levels;}
            d.dimension=dimension==2?2U:dimension==3?3U:4U;d.width=static_cast<std::uint32_t>(width);d.height=std::max(1U,height);
            d.depth=dimension==4?std::max(1U,depth_or_layers):1;d.layers=dimension==4?1:std::max(1U,depth_or_layers);d.levels=levels;d.format=format;d.samples=std::max(1U,samples);
            d.bind=((flags&8)?0U:8U)|((flags&1)?0x20U:0U)|((flags&2)?0x40U:0U)|((flags&4)?0x80U:0U);return d;
        };
        // 後端建立失敗的回覆：GPU 記憶體額度用盡是應用程式可處理的 E_OUTOFMEMORY，其餘為不支援的描述。
        const auto creation_failed=[&](const std::exception& error)->std::uint32_t{
            trace("[d3d12] 建立資源失敗：%s\n",error.what());runtime_.module_events.push_back(std::string("d3d12_note=建立資源失敗：")+error.what());
            return dynamic_cast<const std::bad_alloc*>(&error)?no_memory:invalid;
        };
        // placed：所屬堆積（零複製時以堆積宿主記憶體的對應範圍建立 GPU 別名；GPU 專用堆積則在 heap_offset 建立共用記憶體的資源）。
        const auto make_resource=[&](std::uint32_t heap_type,std::uint32_t cpu_page,std::uint64_t desc_at,std::uint64_t cpu_base,std::uint64_t cpu_limit,std::uint64_t riid,std::uint64_t out,
                                     const D3D12State::MemoryHeap* placed=nullptr,std::uint64_t heap_offset=0,std::uint32_t castable=0,std::uint64_t castable_at=0)->std::uint32_t{
            D3D12State::Resource r;r.heap_type=heap_type;r.cpu_page=heap_type==4?cpu_page:0;guest.read(GuestAddress{desc_at},r.desc);
            if(heap_type==4 && (!cpu_page || cpu_page>3))return invalid;
            const auto word=[&](unsigned at){std::uint32_t value;std::memcpy(&value,r.desc.data()+at,4);return value;};
            r.dimension=word(0);std::memcpy(&r.width,r.desc.data()+16,8);r.height=word(24);r.depth=word(28)&0xffffU;r.levels=word(28)>>16;r.format=word(32);r.samples=word(36);r.flags=word(48);
            if(out)store(out,64,0); // 任何失敗都留下空指標。
            if(r.flags&resource_flag_use_tight_alignment)return invalid;
            trace("[d3d12_resource] heap=%u page=%u dim=%u %llux%ux%u levels=%u fmt=%u samples=%u flags=0x%x placed=%d\n",r.heap_type,r.cpu_page,r.dimension,static_cast<unsigned long long>(r.width),r.height,r.depth,r.levels,r.format,r.samples,r.flags,placed!=nullptr);
            if(r.heap_type<1 || r.heap_type>4 || r.dimension<1 || r.dimension>4 || !r.width)return invalid;
            if(r.dimension==1){r.height=1;r.depth=1;r.levels=1;r.samples=1;if(r.width>(UINT64_C(1)<<31))return no_memory;}
            // MipLevels 為 0 表示完整 mip 鏈：GetDesc 要回傳實際算出的層數（程式依此建立逐層 view），保存的描述一併改寫。
            if(!r.levels){r.levels=1;for(auto size=std::max<std::uint64_t>({r.width,r.height,r.dimension==4?r.depth:1});size>1;size>>=1)++r.levels;
                const auto resolved=static_cast<std::uint16_t>(r.levels);std::memcpy(r.desc.data()+30,&resolved,2);}
            if(!out)return false_ok;
            if(r.dimension==1 && (r.uploads() || r.reads_back())){
                // CPU 可見緩衝：客體記憶體為後備，GPU 使用時再建立影子資源。
                if(cpu_base){
                    if(r.width>cpu_limit)return invalid;r.cpu=cpu_base;r.owned_cpu=false;
                    // 堆積內位移須為宿主分頁倍數（D3D12 緩衝放置對齊 64 KiB）；別名長度補到分頁倍數，不超出堆積映射。
                    if(placed && placed->host && cpu_base>=placed->cpu){
                        const auto offset=cpu_base-placed->cpu;const auto page=static_cast<std::uint64_t>(getpagesize());
                        if(!(offset%page) && offset<placed->host_bytes.size()){
                            const auto length=std::min<std::uint64_t>((r.width+page-1)&~(page-1),placed->host_bytes.size()-offset);
                            if(auto alias=native.graphics_buffer_alias(placed->host,placed->host_bytes.subspan(static_cast<std::size_t>(offset),static_cast<std::size_t>(length)))){alias->gpu_read_only=r.heap_type==2;r.gpu=std::move(alias);r.host_shared=true;}
                        }
                    }
                }else{
                    if(auto [address,pages,host]=map_host_pages(r.width);address){
                        if(auto alias=native.graphics_buffer_alias(pages,host)){alias->gpu_read_only=r.heap_type==2;r.cpu=address;r.gpu=std::move(alias);r.host_shared=true;r.host_mapping=host.size();}
                        else try{memory.unmap(GuestAddress{address},host.size());}catch(const std::exception&){}
                    }
                    if(!r.cpu){r.cpu=allocate_heap(memory,r.width);if(!r.cpu)return no_memory;memory.fill(GuestAddress{r.cpu},0,static_cast<std::size_t>(r.width));}
                }
                r.cpu_size=r.width;
            }else if(r.dimension==1){
                const auto d=graphics_desc(1,r.width,1,1,1,0,1,r.flags);
                // 診斷：X64ARM_D3D12_PLACED_BUFFERS=0／X64ARM_D3D12_PLACED_TEXTURES=0 只讓另一類走 heap 共用（二分繪製問題用）。
                static const bool placed_buffers=[]{const char* value=std::getenv("X64ARM_D3D12_PLACED_BUFFERS");return !value || std::string_view(value)!="0";}();
                try{if(placed && placed->gpu && placed_buffers)r.gpu=native.graphics_resource_placed(d,placed->gpu,heap_offset);if(!r.gpu)r.gpu=native.graphics_resource(d);}catch(const std::exception& error){return creation_failed(error);}
            }else{
                // UMA 的 CUSTOM 堆積可放紋理（不透明版面）；UPLOAD／READBACK 堆積只能放 ROW_MAJOR 紋理，這裡不提供。
                std::uint32_t layout;std::memcpy(&layout,r.desc.data()+44,4);
                if((r.heap_type!=1 && r.heap_type!=4) || (r.heap_type==4 && r.cpu_page>1 && layout))return invalid;
                auto d=graphics_desc(r.dimension,r.width,r.height,r.depth,r.levels,r.format,r.samples,r.flags);
                // 可轉型格式清單只列同一家族時不影響後端配置；列出不同通道配置的格式才需要保留重新解讀的能力。
                if(castable && !castable_at)return invalid;
                for(std::uint32_t i=0;i<castable && !d.recast;++i)d.recast=graphics_format_layout(static_cast<std::uint32_t>(load(castable_at+std::uint64_t{i}*4,32)))!=graphics_format_layout(r.format);
                static const bool placed_textures=[]{const char* value=std::getenv("X64ARM_D3D12_PLACED_TEXTURES");return !value || std::string_view(value)!="0";}();
                try{if(placed && placed->gpu && placed_textures)r.gpu=native.graphics_resource_placed(d,placed->gpu,heap_offset);if(!r.gpu)r.gpu=native.graphics_resource(d);}catch(const std::exception& error){return creation_failed(error);}
            }
            if(r.dimension==1){r.address=bridge.next_address;bridge.next_address+=(r.width+0xffffU)&~UINT64_C(0xffff);}
            const auto object=create(Kind::Resource,self);publish_description(object,r);if(r.address)bridge.addresses[r.address]=object;
            store(object+8,64,r.address); // 客體常式 D3D12ResourceGetGPUVirtualAddress 讀取（紋理為 0）。
            // 診斷：X64ARM_TRACE_D3D12_RESOURCE_LIFETIME=1 列出每個資源的建立（遊戲給的輸出位址、呼叫點）與最後釋放，
            // 用來判斷遊戲物件中空的資源欄位是從未建立還是已被釋放。只讀客體堆疊，不改變結果。
            if(trace_resource_lifetime){std::uint64_t caller=0;try{caller=load(state.reg(Gpr::Rsp),64);}catch(const MemoryFault&){}
                std::fprintf(stderr,"[d3d12_lifetime] create object=0x%llx out=0x%llx dim=%u width=%llu heap=%u placed=%d caller=0x%llx\n",static_cast<unsigned long long>(object),
                    static_cast<unsigned long long>(out),r.dimension,static_cast<unsigned long long>(r.width),r.heap_type,placed!=nullptr,static_cast<unsigned long long>(caller));}
            r.placed=placed!=nullptr;d3d12_trace_memory(bridge,native,graphics_desc);
            bridge.resources[object]=std::move(r);return give(object,riid,out);
        };
        if(member=="CreateCommittedResource" || member=="CreateCommittedResource1" || member=="CreateCommittedResource2" || member=="CreateCommittedResource3"){
            // CreateCommittedResource(heapProps, heapFlags, desc, initialState, clear, riid, out)。
            // 1／2 版多 ProtectedSession；3 版改以 layout 與可轉型格式清單取代初始狀態。
            const unsigned extra=member=="CreateCommittedResource"?0:member=="CreateCommittedResource3"?3:1;
            if(!arg(1) || !arg(3))return finish(invalid);
            const auto created=make_resource(static_cast<std::uint32_t>(load(arg(1),32)),static_cast<std::uint32_t>(load(arg(1)+4,32)),arg(3),0,0,arg(6+extra),arg(7+extra),nullptr,0,extra==3?u32(7):0U,extra==3?arg(8):0);
            if((u32(2)&1U) && created==ok && arg(7+extra))bridge.shareable.insert(load(arg(7+extra),64)); // D3D12_HEAP_FLAG_SHARED
            return finish(created);
        }
        if(member=="CreateHeap" || member=="CreateHeap1"){
            // D3D12_HEAP_DESC：大小、堆積屬性、對齊與旗標（48 bytes）。DEFAULT 堆積的 placed 資源各自配置 GPU 記憶體，不模擬別名。
            const unsigned extra=member=="CreateHeap1"?1:0;if(!arg(1))return finish(invalid);
            D3D12State::MemoryHeap heap;heap.desc=bytes(arg(1),48);std::memcpy(&heap.size,heap.desc.data(),8);std::memcpy(&heap.type,heap.desc.data()+8,4);std::memcpy(&heap.cpu_page,heap.desc.data()+12,4);
            if(!heap.size || heap.type<1 || heap.type>4 || heap.size>(UINT64_C(1)<<31))return finish(heap.size>(UINT64_C(1)<<31)?no_memory:invalid);
            if(!arg(3+extra))return finish(false_ok);
            // GPU 專用堆積：placed 資源共用後端 heap 記憶體（實體記憶體在第一個資源建立時配置）。X64ARM_D3D12_PLACED_ALIASING=0 改回各自配置。
            static const bool placed_aliasing=[]{const char* value=std::getenv("X64ARM_D3D12_PLACED_ALIASING");return !value || std::string_view(value)!="0";}();
            if(placed_aliasing && (heap.type==1 || (heap.type==4 && heap.cpu_page<=1))){
                std::uint32_t flags;std::memcpy(&flags,heap.desc.data()+40,4);
                heap.gpu=native.graphics_heap(heap.size,!(flags&0x1000U)); // D3D12_HEAP_FLAG_CREATE_NOT_ZEROED
            }
            if(heap.type==2 || heap.type==3 || (heap.type==4 && heap.cpu_page>1)){
                if(auto [address,pages,host]=map_host_pages(heap.size);address){heap.cpu=address;heap.host=std::move(pages);heap.host_bytes=host;}
                else {heap.cpu=allocate_heap(memory,heap.size);if(!heap.cpu)return finish(no_memory);memory.fill(GuestAddress{heap.cpu},0,static_cast<std::size_t>(heap.size));}
            }
            std::uint32_t heap_flags;std::memcpy(&heap_flags,heap.desc.data()+40,4);
            const auto object=create(Kind::Heap,self);bridge.memory_heaps[object]=std::move(heap);if(heap_flags&1U)bridge.shareable.insert(object);
            return finish(give(object,arg(2+extra),arg(3+extra)));
        }
        if(member=="OpenExistingHeapFromAddress"){
            // 以應用程式 VirtualAlloc（已提交、PAGE_READWRITE）的整段配置作為 CUSTOM 堆積：WRITE_BACK、L0、跨轉接器共用旗標。
            // placed 資源直接讀寫這段客體記憶體（與 CPU 可見堆積相同的同步路徑）；大小取自 VirtualQuery 的同一區段。
            if(arg(3))store(arg(3),64,0);
            if(!arg(1) || (arg(1)&4095U))return finish(invalid);
            const auto info=virtual_memory_information(memory,arg(1));
            if(info.allocation!=arg(1) || info.base!=arg(1) || info.state!=0x1000U || (info.protection&0xffU)!=0x04U || !info.size)return finish(invalid);
            D3D12State::MemoryHeap heap;heap.size=info.size;heap.type=4;heap.cpu_page=3;heap.cpu=arg(1);heap.external=true;heap.desc.assign(48,0);
            const auto put=[&](std::size_t at,std::uint64_t value,unsigned width){for(unsigned b=0;b<width;++b)heap.desc[at+b]=static_cast<std::uint8_t>(value>>(8*b));};
            put(0,heap.size,8);put(8,4,4);put(12,3,4);put(16,1,4);put(20,1,4);put(24,1,4);put(32,65536,8);put(40,0x21,4);
            if(!arg(3))return finish(false_ok);
            const auto object=create(Kind::Heap,self);bridge.memory_heaps[object]=std::move(heap);return finish(give(object,arg(2),arg(3)));
        }
        if(member=="CreatePlacedResource" || member=="CreatePlacedResource1" || member=="CreatePlacedResource2"){
            // CreatePlacedResource(heap, offset, desc, state, clear, riid, out)；2 版多可轉型格式清單。
            const unsigned extra=member=="CreatePlacedResource2"?2:0;
            const auto heap=bridge.memory_heaps.find(arg(1));if(heap==bridge.memory_heaps.end() || !arg(3))return finish(invalid);
            if(arg(2)>=heap->second.size)return finish(invalid);
            return finish(make_resource(heap->second.type,heap->second.cpu_page,arg(3),heap->second.cpu?heap->second.cpu+arg(2):0,heap->second.size-arg(2),arg(6+extra),arg(7+extra),&heap->second,arg(2),extra?u32(6):0U,extra?arg(7):0));
        }
        if(member=="CreateReservedResource" || member=="CreateReservedResource1" || member=="CreateReservedResource2"){
            // CreateReservedResource(desc, state, clear, riid, out)；1 版多 ProtectedSession；2 版為 (desc, layout, clear, session, 可轉型格式數, 格式, riid, out)。
            // 只保留虛擬範圍，磚由佇列的 UpdateTileMappings 對映到 heap。支援（Tiled Resources Tier 1）：緩衝與 2D 貼圖（含陣列、mip）；
            // 1D、體積（Tier 3）與多重取樣貼圖回 E_INVALIDARG。緩衝上限 4 GiB－64 KiB（後端描述只有 32 位元寬）。
            const unsigned extra=member=="CreateReservedResource"?0:member=="CreateReservedResource1"?1:3;
            const auto riid=arg(4+extra),out=arg(5+extra);if(out)store(out,64,0);
            if(!arg(1) || !native.graphics_tiled_supported())return finish(invalid);
            D3D12State::Resource r;r.heap_type=1;guest.read(GuestAddress{arg(1)},r.desc);
            const auto word=[&](unsigned at){std::uint32_t value;std::memcpy(&value,r.desc.data()+at,4);return value;};
            std::uint64_t alignment;std::memcpy(&alignment,r.desc.data()+8,8);
            r.dimension=word(0);std::memcpy(&r.width,r.desc.data()+16,8);r.height=word(24);r.depth=word(28)&0xffffU;r.levels=word(28)>>16;r.format=word(32);r.samples=word(36);r.flags=word(48);
            const auto layout=word(44);
            trace("[d3d12_resource] reserved dim=%u %llux%ux%u levels=%u fmt=%u samples=%u layout=%u flags=0x%x\n",r.dimension,static_cast<unsigned long long>(r.width),r.height,r.depth,r.levels,r.format,r.samples,layout,r.flags);
            if(!r.width || (alignment && alignment!=65536))return finish(invalid);
            if(r.dimension==1){if(layout!=1 || r.width>UINT64_C(0xffff0000))return finish(r.width>UINT64_C(0xffff0000)?no_memory:invalid);r.height=1;r.depth=1;r.levels=1;r.samples=1;}
            else if(r.dimension!=3 || std::max(1U,r.samples)!=1 || (layout!=2 && layout!=3))return finish(invalid);
            if(!r.levels){r.levels=1;for(auto size=std::max<std::uint64_t>(r.width,r.height);size>1;size>>=1)++r.levels;
                const auto resolved=static_cast<std::uint16_t>(r.levels);std::memcpy(r.desc.data()+30,&resolved,2);}
            if(!out)return finish(false_ok);
            const auto d=graphics_desc(r.dimension,r.width,r.height,r.depth,r.levels,r.format,r.samples,r.flags);
            // UAV 緩衝可能由著色器寫入任意位置（含未對映的磚），仍整塊配置；其餘以堆積分頁承載，第一次對映前共用全零緩衝。
            const bool host_capable=r.dimension==1 && !(r.flags&4U) && native.graphics_tile_pages_supported(r.width);
            try{
                if(host_capable)r.gpu=zero_tile_buffer(bridge.devices.at(self));
                if(!r.gpu)r.gpu=native.graphics_resource_reserved(d,r.width);
            }catch(const std::exception& error){return finish(creation_failed(error));}
            if(!r.gpu){trace("[d3d12] 保留資源建立失敗（後端回傳空值）%s\n","");return finish(invalid);}
            r.reserved=std::make_unique<D3D12State::TileStorage>();
            r.reserved->tiling=native.graphics_resource_tiling(r.gpu);
            r.reserved->host_capable=r.reserved->host_pages=host_capable && r.gpu==bridge.devices.at(self).zero_tiles;
            if(r.reserved->host_pages){static std::atomic<std::uint32_t> tags{};do r.reserved->tag=tags.fetch_add(1,std::memory_order_relaxed)+1;while(!r.reserved->tag);}
            // 診斷：X64ARM_TRACE_D3D12_TILING=1 印出每個保留資源的描述與後端磚資訊，以及 GetResourceTiling 的回覆。
            static const bool trace_tiling=std::getenv("X64ARM_TRACE_D3D12_TILING")!=nullptr;
            if(trace_tiling)std::fprintf(stderr,"[d3d12_tiling] reserved dim=%u %llux%ux%u levels=%u fmt=%u layout=%u flags=0x%x shape=%ux%ux%u tail_level=%u tail_bytes=%llu\n",r.dimension,
                static_cast<unsigned long long>(r.width),r.height,r.depth,r.levels,r.format,layout,r.flags,r.reserved->tiling.shape[0],r.reserved->tiling.shape[1],r.reserved->tiling.shape[2],r.reserved->tiling.first_tail_level,static_cast<unsigned long long>(r.reserved->tiling.tail_bytes));
            if(r.dimension==1){r.address=bridge.next_address;bridge.next_address+=(r.width+0xffffU)&~UINT64_C(0xffff);}
            const auto object=create(Kind::Resource,self);publish_description(object,r);if(r.address)bridge.addresses[r.address]=object;
            store(object+8,64,r.address);
            bridge.resources[object]=std::move(r);return finish(give(object,riid,out));
        }
        if(member=="GetResourceTiling"){
            // GetResourceTiling(resource, 總磚數, packed mip 資訊, 標準磚形狀, 子資源磚資訊數（進／出）, 起始子資源, 子資源磚資訊)。
            // 非分塊資源全部回 0。packed mip 數依後端的 mip 尾段（D3D12 允許依硬體而定），NumTilesForPackedMips 為每個陣列層的磚數。
            const auto found_resource=bridge.resources.find(arg(1));
            const bool tiled=found_resource!=bridge.resources.end() && found_resource->second.reserved;
            const auto layout=tiled?d3d12_tile_layout(found_resource->second):D3D12TileLayout{};
            if(arg(2))store(arg(2),32,tiled?layout.total:0);
            if(arg(3)){
                memory.fill(GuestAddress{arg(3)},0,12);
                if(tiled && found_resource->second.dimension!=1){
                    store(arg(3),8,layout.standard);store(arg(3)+1,8,layout.packed);store(arg(3)+4,32,layout.packed_tiles);store(arg(3)+8,32,layout.packed?layout.packed_start[0]:layout.total);}
            }
            if(arg(4)){
                const auto shape=tiled?found_resource->second.reserved->tiling.shape:std::array<std::uint32_t,3>{};
                store(arg(4),32,shape[0]);store(arg(4)+4,32,shape[1]);store(arg(4)+8,32,shape[2]);
            }
            if(arg(5)){
                const auto requested=static_cast<std::uint32_t>(load(arg(5),32)),first=u32(6);std::uint32_t written=0;
                if(tiled && arg(7))for(auto at=first;at<layout.subresources.size() && written<requested;++at,++written){
                    const auto& s=layout.subresources[at];const auto entry=arg(7)+12ULL*written;
                    store(entry,32,s.width);store(entry+4,16,s.height);store(entry+6,16,s.depth);store(entry+8,32,s.start);
                }
                store(arg(5),32,written);
            }
            if(static const bool trace_tiling=std::getenv("X64ARM_TRACE_D3D12_TILING")!=nullptr;trace_tiling){
                const auto shape=tiled?found_resource->second.reserved->tiling.shape:std::array<std::uint32_t,3>{};
                std::fprintf(stderr,"[d3d12_tiling] query resource=%#llx tiled=%d total=%u standard=%u packed=%u packed_tiles=%u shape=%ux%ux%u out(total=%d packed=%d shape=%d count=%d first=%u array=%d) written=%u\n",
                    static_cast<unsigned long long>(arg(1)),tiled?1:0,layout.total,layout.standard,layout.packed,layout.packed_tiles,shape[0],shape[1],shape[2],arg(2)?1:0,arg(3)?1:0,arg(4)?1:0,arg(5)?1:0,u32(6),arg(7)?1:0,
                    arg(5)?static_cast<unsigned>(load(arg(5),32)):0U);
            }
            return finish(0);
        }
        if(member=="CreateCommandSignature"){
            if(arg(4))store(arg(4),64,0);
            if(!arg(1) || !arg(3))return finish(invalid);
            D3D12State::CommandSignature signature;signature.stride=static_cast<std::uint32_t>(load(arg(1),32));
            const auto count=load(arg(1)+4,32),descs=load(arg(1)+8,64),node=load(arg(1)+16,32);
            if(!count || count>128 || !descs || !signature.stride || (signature.stride&3) || node>1)return finish(invalid);
            std::uint64_t packed=0;bool root_arguments=false;
            for(std::uint64_t i=0;i<count;++i){
                const auto at=descs+i*16;D3D12State::IndirectArgument a;
                a.type=static_cast<std::uint32_t>(load(at,32));a.index=static_cast<std::uint32_t>(load(at+4,32));
                a.offset=static_cast<std::uint32_t>(load(at+8,32));a.count=static_cast<std::uint32_t>(load(at+12,32));
                // DISPATCH_MESH（10）：三個群組數，排列與 Dispatch 相同，由 mesh shader 管線執行。
                if(a.type<=2 || a.type==10){if(i+1!=count)return finish(invalid);signature.operation=a.type;a.size=a.type==0?16:a.type==1?20:12;}
                else if(a.type==3){if(a.index>=32)return finish(invalid);a.size=16;}
                else if(a.type==4)a.size=16;
                else if(a.type<=8){
                    root_arguments=true;const auto root=bridge.roots.find(arg(2));
                    if(root==bridge.roots.end() || bridge.objects.at(arg(2)).device!=self || a.index>=root->second.parameters.size())return finish(invalid);
                    const auto& parameter=root->second.parameters[a.index];
                    const auto expected=a.type==5?1U:a.type-4;
                    if(parameter.type!=expected)return finish(invalid);
                    if(a.type==5){if(!a.count || a.offset>parameter.values || a.count>parameter.values-a.offset)return finish(invalid);a.size=a.count*4;}
                    else a.size=8;
                }else return finish(invalid);
                packed+=a.size;signature.arguments.push_back(a);
            }
            if((signature.arguments.back().type>2 && signature.arguments.back().type!=10) || packed>signature.stride || (!root_arguments && arg(2)))return finish(invalid);
            if(signature.operation==10 && device.mesh_support==NativeGraphics::MeshSupport::None)return finish(invalid);
            if(signature.operation==2 || signature.operation==10)for(const auto& a:signature.arguments)if(a.type==3 || a.type==4)return finish(invalid);
            signature.root=root_arguments?arg(2):0;
            const auto* abi=d3d12abi::find_interface("ID3D12CommandSignature");
            if(read_guid(memory,arg(3))!=abi->iid && read_guid(memory,arg(3))!=iid_unknown)return finish(no_interface);
            if(!arg(4))return finish(false_ok);
            const auto object=create(Kind::CommandSignature,self);bridge.signatures[object]=std::move(signature);
            return finish(give(object,arg(3),arg(4)));
        }
        if(member=="CreateQueryHeap"){
            if(!arg(1))return finish(invalid);
            D3D12State::QueryHeap heap;heap.type=static_cast<std::uint32_t>(load(arg(1),32));heap.count=static_cast<std::uint32_t>(load(arg(1)+4,32));
            if(!heap.count || heap.count>65536)return finish(invalid);
            if(heap.type!=0 && heap.type!=1 && heap.type!=2){report("CreateQueryHeap(type="+std::to_string(heap.type)+")");return finish(not_implemented);}
            if(!arg(3))return finish(false_ok);
            heap.timestamps.resize(heap.count);heap.futures.resize(heap.count);heap.occlusion.resize(heap.count);
            const auto object=create(Kind::QueryHeap,self);bridge.query_heaps[object]=std::move(heap);return finish(give(object,arg(2),arg(3)));
        }
        if(member=="GetResourceAllocationInfo" || member=="GetResourceAllocationInfo1" || member=="GetResourceAllocationInfo2" || member=="GetResourceAllocationInfo3"){
            // GetResourceAllocationInfo(RetVal, visibleMask, count, descs)；1 版多每個資源的 D3D12_RESOURCE_ALLOCATION_INFO1（位移、對齊、大小，24 bytes）；
            // 2 版改用 D3D12_RESOURCE_DESC1（64 bytes，多 SamplerFeedbackMipRegion）；3 版再多每個資源的可轉型格式數量與清單（不影響大小），資訊在第 7 個參數。
            // 大小與對齊取後端 placed 建立的實際需求（與 make_resource 同一份描述轉換），至少 D3D12 的 64 KiB（MSAA 4 MiB）；
            // 應用程式依此配置的資源在 heap 內不會重疊。描述不合法時總大小為 UINT64_MAX（各資源資訊亦同）。
            const bool desc1=member=="GetResourceAllocationInfo2" || member=="GetResourceAllocationInfo3";
            const std::uint64_t stride=desc1?64:56,infos=member=="GetResourceAllocationInfo"?0:member=="GetResourceAllocationInfo3"?arg(7):arg(5);
            std::uint64_t total=0,alignment=0;bool failed=false; // 整體對齊取各資源的最大值（全部是小型資源時為 4 KiB）；沒有資源時為 64 KiB。
            for(std::uint64_t i=0;i<arg(3);++i){const auto at=arg(4)+i*stride;const auto width=load(at+16,64),height=load(at+24,32),word28=load(at+28,32);
                const auto dimension=static_cast<std::uint32_t>(load(at,32));const auto format=static_cast<std::uint32_t>(load(at+32,32)),samples=static_cast<std::uint32_t>(load(at+36,32)),flags=static_cast<std::uint32_t>(load(at+48,32));
                static const bool trace_allocation=std::getenv("X64ARM_TRACE_D3D12_TILING")!=nullptr;
                const auto reject=[&]{
                    failed=true;if(infos){store(infos+i*24,64,UINT64_MAX);store(infos+i*24+8,64,0);store(infos+i*24+16,64,UINT64_MAX);}
                    if(trace_allocation)std::fprintf(stderr,"[d3d12_tiling] allocation 描述不合法 dim=%u %llux%llux%u levels=%u fmt=%u samples=%u flags=0x%x alignment=%llu\n",dimension,
                        static_cast<unsigned long long>(width),static_cast<unsigned long long>(height),static_cast<unsigned>(word28&0xffffU),static_cast<unsigned>(word28>>16),format,samples,flags,
                        static_cast<unsigned long long>(load(at+8,64)));
                };
                if((flags&resource_flag_use_tight_alignment) || dimension<1 || dimension>4 || !width){reject();continue;}
                // 後端無法回報時，依列距（BC 以 4×4 區塊計）估計含 mip 鏈的大小（約為最上層的兩倍）。
                const auto pitch=dimension==1?std::array<std::uint32_t,2>{1U,1U}:graphics_format_pitch(format,static_cast<std::uint32_t>(std::min<std::uint64_t>(width,UINT32_MAX)),static_cast<std::uint32_t>(std::max<std::uint64_t>(height,1)));
                auto size=dimension==1?width:std::uint64_t{pitch[0]}*pitch[1]*std::max<std::uint64_t>(word28&0xffffU,1)*std::max<std::uint32_t>(samples,1)*2;
                std::uint64_t align=samples>1?0x400000:0x10000;
                // 描述的 Alignment：0 為預設（一般 64 KiB、MSAA 4 MiB）。小型貼圖可要求較小的對齊：非 MSAA 且不是 render target／depth stencil 的貼圖
                // 可用 4 KiB，MSAA 貼圖可用 64 KiB，條件是最上層 mip 以「較小對齊為磚大小」估計的磚數不超過 16（磚形與分塊資源的標準磚相同、
                // 每邊縮為 1/4）。不符合條件或其他數值視為不合法描述（大小 UINT64_MAX）。緩衝只接受 0 與 64 KiB。
                // 應用程式以此判斷小貼圖能否放進小型資源 heap；一律回 64 KiB 時，Forza Horizon 6 改把 32×32 這類貼圖建成保留資源，
                // 之後以磚數計算時除以零。
                const auto requested_alignment=load(at+8,64);bool small_alignment=false;
                if(requested_alignment && requested_alignment!=align){
                    const auto reduced=samples>1?UINT64_C(0x10000):UINT64_C(0x1000);bool allowed=false;
                    if(dimension!=1 && requested_alignment==reduced && (samples>1 || !(flags&3U))){
                        // 壓縮格式以 4×4 區塊為單位；每塊磚的區塊數（2 的次方）拆成近似等邊，3D 貼圖分到三個方向，寬、高依序取較大的一份
                        //（與標準磚的 2D／3D 形狀同一規則）。3D 貼圖若逐片以 2D 磚計算，32×32×32 的 BC1 會被誤判為不合法。
                        const auto block=graphics_format_pitch(format,4,4)[1]==1?UINT64_C(4):UINT64_C(1);
                        const auto cell=std::uint64_t{graphics_format_pitch(format,static_cast<std::uint32_t>(block),static_cast<std::uint32_t>(block))[0]}*std::max<std::uint32_t>(samples,1);
                        if(cell && cell<=reduced){
                            const auto power=static_cast<unsigned>(std::bit_width(reduced/cell))-1U;
                            const bool volume=dimension==4;
                            const auto along=[&](std::uint64_t extent,unsigned bits){const auto side=block<<bits;return (std::max<std::uint64_t>(extent,1)+side-1)/side;};
                            const auto tiles=volume?along(width,(power+2)/3)*along(height,(power+1)/3)*((std::max<std::uint64_t>(word28&0xffffU,1)+(UINT64_C(1)<<(power/3))-1)>>(power/3)):
                                along(width,(power+1)/2)*along(height,power/2);
                            allowed=tiles<=16;
                        }
                    }else if(dimension!=1 && samples<=1 && requested_alignment==0x400000)allowed=true;
                    if(!allowed){reject();continue;}
                    small_alignment=requested_alignment<align;align=requested_alignment;
                }
                if(width<=UINT32_MAX){
                    const auto need=native.graphics_resource_allocation(graphics_desc(dimension,width,static_cast<std::uint32_t>(height),static_cast<std::uint32_t>(word28&0xffffU),static_cast<std::uint32_t>(word28>>16),format,samples,flags));
                    // 小對齊時回報的對齊就是要求的數值；後端 heap 需要更大的對齊時，placed 建立會改用獨立資源（不共用 heap 記憶體）。
                    // 後端有回報就採用實際大小（與 placed 建立時的檢查相同）；上面的估計約為實際的 1.5～2 倍，會讓應用程式的貼圖池開得過大。
                    if(need.size)size=need.size;if(need.alignment && !small_alignment)align=std::max(align,need.alignment);
                }
                if(trace_allocation)
                    std::fprintf(stderr,"[d3d12_tiling] allocation dim=%u %llux%llux%u levels=%u fmt=%u samples=%u flags=0x%x requested_alignment=%llu alignment=%llu\n",dimension,static_cast<unsigned long long>(width),
                        static_cast<unsigned long long>(height),static_cast<unsigned>(word28&0xffffU),static_cast<unsigned>(word28>>16),format,samples,flags,static_cast<unsigned long long>(requested_alignment),static_cast<unsigned long long>(align));
                size=(size+align-1)&~(align-1);
                const auto offset=(total+align-1)&~(align-1);
                if(infos){store(infos+i*24,64,offset);store(infos+i*24+8,64,align);store(infos+i*24+16,64,size);}
                alignment=std::max(alignment,align);total=offset+size;}
            if(failed)total=UINT64_MAX;if(!alignment)alignment=0x10000;
            if(arg(1)){store(arg(1),64,total);store(arg(1)+8,64,alignment);}return finish(arg(1));
        }
        if(member=="GetCopyableFootprints" || member=="GetCopyableFootprints1"){
            // RESOURCE_DESC1 前 56 位元組與 RESOURCE_DESC 相同。
            // (desc, first, count, base, layouts, rows, row_sizes, total)：列距 256、子資源偏移 512 對齊。
            if(!arg(1))return finish(0);
            const auto d=bytes(arg(1),56);const auto word=[&](unsigned at){std::uint32_t value;std::memcpy(&value,d.data()+at,4);return value;};
            if(word(48)&resource_flag_use_tight_alignment){
                if(arg(8))store(arg(8),64,UINT64_MAX);
                return finish(0);
            }
            std::uint64_t width;std::memcpy(&width,d.data()+16,8);const auto dimension=word(0),height=dimension==1?1U:word(24),depth_or_layers=dimension==1?1U:(word(28)&0xffffU),format=word(32);
            auto levels=dimension==1?1U:(word(28)>>16);if(!levels){levels=1;for(auto size=std::max<std::uint64_t>({width,height,dimension==4?depth_or_layers:1U});size>1;size>>=1)++levels;}
            std::uint64_t offset=0,total=0;
            // 平面式深度模板：子資源索引含平面（深度平面在前、stencil 平面在後），各平面以自己的元素大小計算足跡。
            const auto per_plane=levels*(dimension==4?1U:std::max(1U,depth_or_layers));
            for(std::uint32_t i=0;i<u32(3);++i){
                const auto sub=u32(2)+i;const auto level=sub%levels;
                const auto element_format=d3d12_plane_format(format,sub/per_plane);
                const auto block=graphics_format_bc_family(element_format)?4U:1U;
                // 足跡描述實體區塊範圍，取樣仍使用資源本身的邏輯 mip 尺寸。
                const std::uint64_t w=(std::max<std::uint64_t>(1,width>>level)+block-1)&~std::uint64_t{block-1};
                const std::uint32_t h=(std::max(1U,height>>level)+block-1)&~(block-1),z=dimension==4?std::max(1U,depth_or_layers>>level):1U;
                const auto pitch=dimension==1?std::array<std::uint32_t,2>{static_cast<std::uint32_t>(w),1U}:graphics_format_pitch(element_format,static_cast<std::uint32_t>(w),h);
                const auto row=(std::uint64_t{pitch[0]}+255U)&~UINT64_C(255);offset=(offset+511U)&~UINT64_C(511);
                if(arg(5)){const auto at=arg(5)+i*32;store(at,64,arg(4)+offset);store(at+8,32,element_format);store(at+12,32,w);store(at+16,32,h);store(at+20,32,z);store(at+24,32,row);}
                if(arg(6))store(arg(6)+i*4,32,pitch[1]);if(arg(7))store(arg(7)+i*8,64,pitch[0]);
                const auto size=row*(std::uint64_t{pitch[1]}*z-1)+pitch[0];total=offset+size;offset=total;
            }
            if(arg(8))store(arg(8),64,total);return finish(0);
        }
        // 描述元建立：寫入目的堆積的對應槽。
        if(const auto transfer=d3d12_descriptor_transfer(member);call && transfer!=DescriptorTransfer::None){
            d3d12_transfer_descriptors(bridge,d3d12_submitter_.get(),memory,d3d12_descriptor_arguments(*call,transfer),transfer);
            return finish(0);
        }
        if(member=="CreateShaderResourceView" || member=="CreateUnorderedAccessView"){
            const bool uav=member=="CreateUnorderedAccessView";const auto handle=arg(uav?4:3),desc=arg(uav?3:2);
            auto write=write_descriptor(handle);if(!write)return finish(0);auto* const target=&write.value;
            if(!arg(1)){target->type=uav?D3D12State::Descriptor::Type::Unordered:D3D12State::Descriptor::Type::Shader;return finish(0);} // 空描述元。
            const auto r=bridge.resources.find(arg(1));if(r==bridge.resources.end())return finish(0);
            auto& resource=r->second;target->type=uav?D3D12State::Descriptor::Type::Unordered:D3D12State::Descriptor::Type::Shader;target->resource=arg(1);
            if(resource.reserved && resource.dimension==1)std::atomic_ref<std::uint8_t>(resource.reserved->viewed).store(1,std::memory_order_relaxed);
            if(static const char* const width_text=std::getenv("X64ARM_TRACE_D3D12_DST_WIDTH");width_text && uav && resource.width==std::strtoull(width_text,nullptr,10))
                std::fprintf(stderr,"d3d12_dst UAV 建立 資源=%llx 寬=%llu\n",static_cast<unsigned long long>(arg(1)),static_cast<unsigned long long>(resource.width));
            GraphicsView v;v.format=resource.format;v.levels=resource.levels;v.slices=resource.dimension==4?1:resource.depth;
            if(desc){
                v.format=static_cast<std::uint32_t>(load(desc,32));if(!v.format)v.format=resource.format;
                const auto view_dimension=static_cast<std::uint32_t>(load(desc+4,32));v.dimension=view_dimension;
                if(view_dimension==1){
                    const auto base=uav?8U:16U;const std::uint64_t first=load(desc+base,64),count=load(desc+base+8,32);const std::uint32_t stride=static_cast<std::uint32_t>(load(desc+base+12,32)),flags=static_cast<std::uint32_t>(load(desc+base+(uav?24:16),32));
                    const auto element=stride?stride:(flags&1)?4U:std::max(1U,graphics_format_bytes(v.format));
                    v.first=static_cast<std::uint32_t>(first*element);v.count=static_cast<std::uint32_t>(count*element);v.flags=flags&1;if(stride){resource.structure=stride;v.stride=stride;}
                    // 診斷（X64ARM_TRACE_D3D12_TYPED_UAV=1）：型別化 UAV 緩衝 view 的格式與起點對齊（每組只列一次）。
                    if(static const bool trace_typed=std::getenv("X64ARM_TRACE_D3D12_TYPED_UAV")!=nullptr;trace_typed && uav && !stride && !(flags&1)){
                        static std::mutex typed_mutex;static std::set<std::array<std::uint32_t,3>> seen;const std::lock_guard lock(typed_mutex);
                        const std::array<std::uint32_t,3> key{v.format,static_cast<std::uint32_t>(v.first%16U),static_cast<std::uint32_t>(std::min<std::uint64_t>(count,2))};
                        if(seen.insert(key).second)std::fprintf(stderr,"[d3d12_typed_uav] format=%u first_bytes=%u first_mod16=%u elements=%llu\n",v.format,v.first,v.first%16U,static_cast<unsigned long long>(count));
                    }
                    // 結構化／原始緩衝在 SPIR-V 路徑為 uint 紋理緩衝；HLSLcc 路徑以裝置緩衝綁定、不使用格式。
                    if(stride || (flags&1) || v.format==39)v.format=42;
                }else if(!uav){
                    // Shader4ComponentMapping（+8）：非預設（0x1688＝R、G、B、A）時保存，由後端建立對應 swizzle 的貼圖 view。
                    if(const auto mapping=static_cast<std::uint32_t>(load(desc+8,32));mapping!=0x1688U)v.swizzle=(mapping&0xfffU)|0x1000U;
                    v.level=static_cast<std::uint32_t>(load(desc+16,32));const auto levels=static_cast<std::uint32_t>(load(desc+20,32));v.levels=levels==UINT32_MAX?resource.levels-v.level:std::max(1U,levels);
                    if(view_dimension==3 || view_dimension==5){v.slice=static_cast<std::uint32_t>(load(desc+24,32));v.slices=static_cast<std::uint32_t>(load(desc+28,32));}
                    // TEXCUBE_ARRAY：First2DArrayFace 與 NumCubes，後者以 Cube 為單位。
                    else if(view_dimension==10){v.slice=static_cast<std::uint32_t>(load(desc+24,32));const auto cubes=static_cast<std::uint32_t>(load(desc+28,32));v.slices=cubes==UINT32_MAX?UINT32_MAX:cubes*6;}
                    // TEX2DMS 沒有 mip 欄位；TEX2DMS_ARRAY 的兩個欄位是 FirstArraySlice 與 ArraySize。
                    else if(view_dimension==6 || view_dimension==7){v.level=0;v.levels=1;if(view_dimension==7){v.slice=static_cast<std::uint32_t>(load(desc+16,32));v.slices=static_cast<std::uint32_t>(load(desc+20,32));}}
                }else{
                    v.level=static_cast<std::uint32_t>(load(desc+8,32));v.levels=1;
                    if(view_dimension==3 || view_dimension==5 || view_dimension==8){v.slice=static_cast<std::uint32_t>(load(desc+12,32));v.slices=static_cast<std::uint32_t>(load(desc+16,32));
                        if(view_dimension==8 && v.slices==UINT32_MAX){const auto depth=std::max(1U,resource.depth>>std::min(v.level,31U));v.slices=v.slice<depth?depth-v.slice:0;}}
                }
                // ArraySize／NumCubes 為 UINT_MAX 表示其餘全部；立方體只取整數個 Cube。
                if(v.slices==UINT32_MAX){const auto total=resource.dimension==4?1U:std::max(1U,static_cast<std::uint32_t>(resource.depth));v.slices=v.slice<total?total-v.slice:0;if(view_dimension==10)v.slices-=v.slices%6;}
            }else if(resource.dimension==1){v.first=0;v.count=static_cast<std::uint32_t>(resource.width);v.levels=1;v.format=42;}
            if(static const char* const width_text=std::getenv("X64ARM_TRACE_D3D12_VIEW_WIDTH");width_text && resource.width==std::strtoull(width_text,nullptr,10))
                std::fprintf(stderr,"d3d12_view kind=%s handle=%llx resource=%llx gpu_ptr=%p requested_format=%u view_format=%u resource_format=%u dimension=%u width=%llu height=%u view_dimension=%u flags=%u\n",
                    uav?"uav":"srv",static_cast<unsigned long long>(handle),static_cast<unsigned long long>(arg(1)),static_cast<void*>(resource.gpu.get()),
                    desc?static_cast<unsigned>(load(desc,32)):0U,v.format,resource.format,resource.dimension,static_cast<unsigned long long>(resource.width),resource.height,v.dimension,v.flags);
            // 鏡像值快取隨描述元複製共用；X64ARM_D3D12_MIRROR_CACHE=0 時不填入。
            static const bool mirror_cache=[] {const auto* text=std::getenv("X64ARM_D3D12_MIRROR_CACHE");return !text || std::string_view(text)!="0";}();
            auto data=std::make_shared<D3D12State::DescriptorData>();data->view=std::move(v);if(mirror_cache)data->mirror.emplace();
            // D3D12_BUFFER_UAV.CounterOffsetInBytes（UAV 描述 +24）：計數器所在的 4 位元組，需 4096 對齊（D3D12_UAV_COUNTER_PLACEMENT_ALIGNMENT）。
            if(uav && arg(2) && bridge.resources.contains(arg(2))){data->counter=arg(2);data->counter_offset=desc && load(desc+4,32)==1?load(desc+24,64):0;}
            target->data=std::move(data);return finish(0);
        }
        if(member=="CreateSampler"){
            auto write=write_descriptor(arg(2));if(!write || !arg(1)){write.cancel();return finish(0);}auto* const target=&write.value;
            auto data=std::make_shared<D3D12State::DescriptorData>();data->sampler=native.graphics_sampler(bytes(arg(1),52));
            target->type=D3D12State::Descriptor::Type::Sampler;target->data=std::move(data);return finish(0);
        }
        report(symbol);return finish(not_implemented);
    }
    if(kind==Kind::DescriptorHeap){
        auto& heap=bridge.heaps.at(self);
        if(member=="GetDesc"){if(arg(1)){store(arg(1),32,heap.type);store(arg(1)+4,32,heap.count);store(arg(1)+8,32,heap.visible?1:0);store(arg(1)+12,32,0);}return finish(arg(1));}
        if(member=="GetCPUDescriptorHandleForHeapStart"){if(arg(1))store(arg(1),64,heap.cpu);return finish(arg(1));}
        if(member=="GetGPUDescriptorHandleForHeapStart"){if(arg(1))store(arg(1),64,heap.gpu);return finish(arg(1));}
        report(symbol);return finish(not_implemented);
    }
    if(kind==Kind::Resource){
        auto& r=bridge.resources.at(self);
        if(member=="GetGPUVirtualAddress")return finish(r.address);
        if(member=="GetDesc"){if(arg(1))memory.write(GuestAddress{arg(1)},r.desc);return finish(arg(1));}
        if(member=="Map"){
            // 不透明版面的紋理沒有可用指標；ppData 為 NULL 只是先取得 CPU 位址範圍，供 Write／ReadFromSubresource 使用。
            if(r.cpu_texture() && !arg(3))return finish(ok);
            if(!r.cpu)return finish(invalid);
            // READBACK：映射時取得 GPU 最新內容；零複製資源只需等寫入它的提交完成。
            const auto writes=[&]{const std::lock_guard lock(bridge.resource_lock(self));
                // 不等待時保留未完成的寫入旗標（見 d3d12_map_no_wait）。
                if(r.host_shared && d3d12_map_no_wait() && r.gpu_writes && !r.gpu_writes->load(std::memory_order_acquire))return std::shared_ptr<const std::atomic<bool>>{};
                return std::exchange(r.gpu_writes,nullptr);}();
            if(writes && !writes->load(std::memory_order_acquire)){count_sync("map_wait_gpu_writes");native.graphics_flush(true);}
            if(r.reads_back() && r.gpu)read_back(self);
            if(arg(3))store(arg(3),64,r.cpu);return finish(ok);
        }
        if(member=="Unmap")return finish(0);
        if(member=="WriteToSubresource" || member=="ReadFromSubresource"){
            // WriteToSubresource(子資源, 範圍, 來源, 列距, 深度距)；ReadFromSubresource(目的, 列距, 深度距, 子資源, 範圍)。
            const bool write=member=="WriteToSubresource";
            const auto subresource=static_cast<std::uint32_t>(arg(write?1:4));const auto box_at=arg(write?2:5),data_at=arg(write?3:1);
            const auto row_pitch=static_cast<std::uint32_t>(arg(write?4:2)),depth_pitch=static_cast<std::uint32_t>(arg(write?5:3));
            if(!data_at)return finish(invalid);
            std::array<std::uint32_t,6> box{};if(box_at)for(unsigned i=0;i<6;++i)box[i]=static_cast<std::uint32_t>(load(box_at+i*4,32));
            if(r.dimension==1){
                if(!r.cpu || subresource)return finish(invalid);
                const std::uint64_t first=box_at?box[0]:0,last=box_at?box[3]:r.width;if(last<first || last>r.width)return finish(invalid);
                if(last==first)return finish(ok);
                if(write)memory.write(GuestAddress{r.cpu+first},bytes(data_at,static_cast<std::size_t>(last-first)));
                else memory.write(GuestAddress{data_at},bytes(r.cpu+first,static_cast<std::size_t>(last-first)));
                return finish(ok);
            }
            if(!r.cpu_texture() || !r.gpu)return finish(invalid);
            const auto level=subresource%r.levels,layer=subresource/r.levels;if(layer>=(r.dimension==4?1U:r.depth))return finish(invalid);
            const auto w=std::max(1U,static_cast<std::uint32_t>(r.width>>level)),h=std::max(1U,r.height>>level),d=r.dimension==4?std::max(1U,r.depth>>level):1U;
            if(!box_at)box={0,0,0,w,h,d};
            if(box[3]>w || box[4]>h || box[5]>d || box[0]>box[3] || box[1]>box[4] || box[2]>box[5])return finish(invalid);
            if(box[0]==box[3] || box[1]==box[4] || box[2]==box[5])return finish(ok);
            const auto pitch=graphics_format_pitch(r.format,box[3]-box[0],box[4]-box[1]);const auto slices=box[5]-box[2];
            GraphicsView view{r.gpu};view.level=level;view.slice=layer;
            if(write){
                std::vector<std::uint8_t> data(std::size_t{pitch[0]}*pitch[1]*slices);
                for(std::uint32_t slice=0;slice<slices;++slice)for(std::uint32_t row=0;row<pitch[1];++row)
                    memory.read(GuestAddress{data_at+std::uint64_t{slice}*depth_pitch+std::uint64_t{row}*row_pitch},std::span<std::uint8_t>(data.data()+(std::size_t{slice}*pitch[1]+row)*pitch[0],pitch[0]));
                native.graphics_write_region(view,data,pitch[0],pitch[0]*pitch[1],box);
                return finish(ok);
            }
            // 讀回整個子資源（緊密排列），再取出範圍；x、y 依格式換算成位元組與區塊列（壓縮格式的範圍對齊區塊）。
            count_sync("texture_read_subresource");native.graphics_flush(true);const auto data=native.graphics_read(view);
            const auto full=graphics_format_pitch(r.format,w,h);
            const std::size_t skip_x=box[0]?graphics_format_pitch(r.format,box[0],1)[0]:0,skip_y=box[1]?graphics_format_pitch(r.format,1,box[1])[1]:0;
            for(std::uint32_t slice=0;slice<slices;++slice)for(std::uint32_t row=0;row<pitch[1];++row){
                const std::size_t from=(std::size_t{box[2]+slice}*full[1]+skip_y+row)*full[0]+skip_x;if(from+pitch[0]>data.size())return finish(invalid);
                memory.write(GuestAddress{data_at+std::uint64_t{slice}*depth_pitch+std::uint64_t{row}*row_pitch},std::span<const std::uint8_t>(data).subspan(from,pitch[0]));
            }
            return finish(ok);
        }
        if(member=="GetHeapProperties"){if(arg(1)){store(arg(1),32,r.heap_type);store(arg(1)+4,32,r.cpu_page);store(arg(1)+8,32,r.heap_type==4?1:0);store(arg(1)+12,32,1);store(arg(1)+16,32,1);}if(arg(2))store(arg(2),32,0);return finish(ok);}
        report(symbol);return finish(not_implemented);
    }
    if(kind==Kind::Fence){
        // worker 上的 GetCompletedValue 只以原子讀取目前值，不套用待完成通知：套用會觸發 fence 事件，而喚醒等待者
        // 必須在協調者完成；協調者在有待完成通知時每 0.25 ms 輪詢套用。
        if(d3d12_worker_context() && member=="GetCompletedValue"){
            auto& polled=*bridge.fences.at(self);polled.queries.fetch_add(1,std::memory_order_relaxed);
            const auto value=polled.value.load(std::memory_order_acquire);
            trace_d3d12_fence("worker_query",self,value,0);return finish(value);
        }
        poll_gpu_signals(memory,d3d12_unlocked_call());
        auto& fence=*bridge.fences.at(self);
        const auto signal=[&](std::uint64_t value){d3d12_signal_fence(memory,self,value);};
        if(member=="GetCompletedValue"){const auto value=fence.value.load(std::memory_order_acquire);trace_d3d12_fence("query",self,value,0);return finish(value);}
        if(member=="Signal"){signal(arg(1));return finish(ok);}
        if(member=="SetEventOnCompletion"){
            const auto value=fence.value.load(std::memory_order_acquire);
            // 診斷（X64ARM_TRACE_D3D12）：登記的目標值、目前值與事件 handle（queue 欄位放事件 handle），與 complete 紀錄對照可看出誰的完成沒到。
            trace_d3d12_fence("event_register",self,arg(1),value,arg(2));
            if(auto* wait_trace=d3d12_fence_wait_trace();wait_trace && value<arg(1)){static std::mutex trace_mutex;const std::lock_guard trace_lock(trace_mutex);
                std::fprintf(wait_trace,"R %.6f %llx %llu %llu %llu %llx\n",d3d12_trace_seconds(),static_cast<unsigned long long>(self),static_cast<unsigned long long>(arg(1)),static_cast<unsigned long long>(value),
                    static_cast<unsigned long long>(fence.submitted.load(std::memory_order_acquire)),static_cast<unsigned long long>(arg(2)));std::fflush(wait_trace);}
            if(!arg(2)){
                if(value>=arg(1))return finish(ok);
                if(runtime_.wait_objects.size()>=process_handle_limit)return finish(no_memory);
                const auto handle=runtime_.allocate_wait_handle();WaitObject event;event.kind=WaitObject::Kind::Event;event.maximum=1;
                runtime_.wait_objects.emplace(handle,std::move(event));
                fence.events.emplace_back(arg(1),handle);park_on_event(handle);return std::nullopt;
            }
            const auto event=runtime_.wait_objects.find(arg(2));
            if(event==runtime_.wait_objects.end() || event->second.kind!=WaitObject::Kind::Event)return finish(invalid);
            if(!(event->second.access&2U))return finish(0x80070005U);
            if(value>=arg(1))event->second.set_signal(true);else fence.events.emplace_back(arg(1),arg(2));
            return finish(ok);
        }
        if(member=="GetCreationFlags")return finish(fence.flags);
        report(symbol);return finish(not_implemented);
    }
    if(kind==Kind::Allocator){if(member=="Reset")return finish(ok);report(symbol);return finish(not_implemented);}
    if(kind==Kind::PipelineLibrary){
        auto& library=bridge.libraries.at(self);
        const auto text=[&](std::uint64_t at){return read_utf16(memory,GuestAddress{at},32768);};
        if(member=="StorePipeline"){
            // 名稱不可重複；庫持有 PSO 參照直到釋放。
            if(!arg(1) || !arg(2))return finish(invalid);const auto pipeline=bridge.objects.find(arg(2));
            if(pipeline==bridge.objects.end() || pipeline->second.kind!=Kind::Pipeline)return finish(invalid);
            const auto name=text(arg(1));if(library.contains(name))return finish(invalid);
            (void)d3d12_adjust_references(memory,arg(2),true);library.emplace(name,arg(2));return finish(ok);
        }
        if(member=="LoadGraphicsPipeline" || member=="LoadComputePipeline" || member=="LoadPipeline"){
            // 找不到名稱回 E_INVALIDARG；找到時依呼叫端描述建立 PSO（與驅動重用已編譯結果相同，回傳等價物件）。
            if(!arg(1) || !arg(2))return finish(invalid);if(arg(4))store(arg(4),64,0);
            if(!library.contains(text(arg(1))))return finish(invalid);
            const auto owner=found->second.device,desc=arg(2),riid=arg(3),out=arg(4);
            // 轉呼叫裝置的建立函式時暫時改寫參數暫存器。著色器仍在背景編譯時建立函式回傳空值（呼叫者停駐，之後以原本的
            // PipelineLibrary.Load* 重試）：先還原暫存器，否則重試時 RCX 是裝置物件，會落到裝置分支回 E_NOTIMPL、PSO 為空
            // （FINAL FANTASY VII REBIRTH 因此 Dispatch 缺少運算管線後當機）。
            std::array<std::uint64_t,4> saved{state.reg(Gpr::Rcx),state.reg(Gpr::Rdx),state.reg(Gpr::R8),state.reg(Gpr::R9)};
            state.reg(Gpr::Rcx)=owner;state.reg(Gpr::Rdx)=desc;state.reg(Gpr::R8)=riid;state.reg(Gpr::R9)=out;
            const auto target=member=="LoadGraphicsPipeline"?"Device.CreateGraphicsPipelineState":member=="LoadComputePipeline"?"Device.CreateComputePipelineState":"Device.CreatePipelineState";
            struct Forward {std::array<std::uint64_t,4>*& slot;~Forward(){slot=nullptr;}} forward{d3d12_forward_registers()=&saved};
            auto result=invoke_d3d12(state,memory,WindowsServiceDescriptor{"internal-d3d12",target,4});
            return result;
        }
        std::vector<std::uint8_t> serialized(library_magic.begin(),library_magic.end());
        const auto append=[&](std::uint32_t value){for(unsigned b=0;b<4;++b)serialized.push_back(static_cast<std::uint8_t>(value>>(8*b)));};
        append(static_cast<std::uint32_t>(library.size()));
        for(const auto& [name,pipeline]:library){(void)pipeline;append(static_cast<std::uint32_t>(name.size()));for(const auto c:name){serialized.push_back(static_cast<std::uint8_t>(c));serialized.push_back(static_cast<std::uint8_t>(c>>8));}}
        if(member=="GetSerializedSize")return finish(serialized.size());
        if(member=="Serialize"){if(!arg(1) || arg(2)<serialized.size())return finish(invalid);memory.write(GuestAddress{arg(1)},serialized);return finish(ok);}
        report(symbol);return finish(not_implemented);
    }
    if(kind==Kind::Heap){
        auto& heap=bridge.memory_heaps.at(self);
        if(member=="GetDesc"){if(arg(1))memory.write(GuestAddress{arg(1)},heap.desc);return finish(arg(1));}
        report(symbol);return finish(not_implemented);
    }
    if(kind==Kind::RootSignature || kind==Kind::Pipeline || kind==Kind::QueryHeap){
        if(member=="GetCachedBlob"){if(arg(1))store(arg(1),64,0);return finish(not_implemented);}
        report(symbol);return finish(not_implemented);
    }
    if(kind==Kind::List){
        // 錄製只讀描述元（RTV／DSV／UAV 清除在錄製時解析），不標記鏡像待更新：worker 上的錄製不持圖形鎖。
        auto& list=bridge.lists.at(self);
        if(member=="GetType")return finish(list.type);
        struct InvalidTrace {const D3D12State::List& list;bool before;std::string_view member;bool enabled;
            ~InvalidTrace(){if(enabled && !before && list.invalid_recording)std::fprintf(stderr,"[d3d12] 無效錄製：List.%.*s\n",static_cast<int>(member.size()),member.data());}
        } invalid_trace{list,list.invalid_recording,member,trace_d3d12};
        if(member=="Reset"){
            if(list.root_buffer)store(list.root_buffer,32,0);
            // 錄製內容在提交時整份移入快照，清單容量歸零：依上一份快照的命令數預留，避免錄製時反覆擴容搬移（每幀數千個命令）。
            const auto previous=list.submitted?list.submitted->commands.size():list.commands.size();
            if(list.submitted && d3d12_submitter_){const std::lock_guard lock(bridge.retired_mutex);bridge.retired_programs.push_back(std::move(list.submitted));}
            list.submitted.reset();list.commands.clear();list.commands.reserve(std::min<std::size_t>(previous,65536));list.callbacks.clear();list.readback_targets.clear();list.open=true;list.invalid_recording=false;list.in_pass=false;list.pass_end.clear();list.allocator=arg(1);if(arg(2))list.commands.push_back({"SetPipelineState",{arg(2)},{},{}});return finish(ok);}
        if(!list.open)return finish(member=="Close"?fail:0);
        d3d12_drain_recording(memory,list);
        if(member=="Close"){
            if(list.root_buffer)store(list.root_buffer,32,root_buffer_capacity);
            list.open=false;return finish(list.invalid_recording?invalid:ok);
        }
        if(member=="ExecuteBundle"){
            const auto bundle=bridge.lists.find(arg(1));
            if(list.type!=0 || bundle==bridge.lists.end() || bundle->second.type!=1 || bundle->second.open || bundle->second.invalid_recording || bridge.objects.at(arg(1)).device!=found->second.device){list.invalid_recording=true;return finish(0);}
        }
        if(list.type==1 && member=="SetPredication"){list.invalid_recording=true;return finish(0);}
        // ID3D12GraphicsCommandList1::AtomicCopyBufferUINT(64)：(目的, 位移, 來源, 位移, 相依數, 相依資源, 範圍)。命令依序執行，
        // 相依資源先前的寫入都已完成；內容等同 4／8 位元組的緩衝複製。
        if(member=="AtomicCopyBufferUINT" || member=="AtomicCopyBufferUINT64"){
            const std::uint64_t size=member=="AtomicCopyBufferUINT"?4:8;
            if(list.type==1 || !bridge.resources.contains(arg(1)) || !bridge.resources.contains(arg(3)) || arg(2)%size || arg(4)%size){list.invalid_recording=true;return finish(0);}
            if(bridge.resources.at(arg(1)).reads_back())list.readback_targets.push_back(arg(1));
            D3D12State::Command copy;copy.op=std::string_view{"CopyBufferRegion"};copy.values={arg(1),arg(2),arg(3),arg(4),size};
            list.commands.push_back(std::move(copy));return finish(0);
        }
        if(member=="DispatchMesh"){
            const auto x=u32(1),y=u32(2),z=u32(3);
            if(device.mesh_support==NativeGraphics::MeshSupport::None || list.type>1 ||
               x>=65536 || y>=65536 || z>=65536 || std::uint64_t{x}*y*z>(UINT64_C(1)<<22)){
                list.invalid_recording=true;return finish(0);
            }
        }
        if(list.type==1 && member=="ExecuteIndirect"){
            const auto signature=bridge.signatures.find(arg(1));
            if(arg(5) || signature==bridge.signatures.end() || signature->second.arguments.size()!=1 || signature->second.operation==2){list.invalid_recording=true;return finish(0);}
        }
        // 錄製：保留原始參數與需要立即讀取的客體資料。
        // ID3D12GraphicsCommandList4 render pass：BeginRenderPass(NumRenderTargets, pRenderTargets, pDepthStencil, Flags) 在錄製時展開成
        // 既有的清除與 OMSetRenderTargets 命令（CLEAR 開始存取＝整個 view 清除；DISCARD／PRESERVE／NO_ACCESS 不動內容），
        // RESOLVE 結束存取於 EndRenderPass 展開成逐子資源的 ResolveSubresource。x64 結構：RENDER_TARGET_DESC 88 位元組
        //（描述元 0、開始存取 8、結束存取 32）、DEPTH_STENCIL_DESC 168 位元組（描述元 0、深度／模板開始 8／32、結束 56／112）。
        // render pass 只能在直接命令清單內開啟，且不可巢狀；EndRenderPass 必須與 BeginRenderPass 成對。
        if(member=="BeginRenderPass"){
            const auto count=u32(1);
            if(list.type!=0 || list.in_pass || count>8 || (count && !arg(2))){list.invalid_recording=true;return finish(0);}
            list.in_pass=true;list.pass_end.clear();
            const auto ending=[&](std::uint64_t access){
                if(static_cast<std::uint32_t>(load(access,32))!=2)return;
                const auto source=load(access+8,64),destination=load(access+16,64),parameters=load(access+32,64);const auto subresources=std::min(static_cast<std::uint32_t>(load(access+24,32)),4096U);
                const auto format=load(access+40,32);
                for(std::uint32_t i=0;i<subresources && parameters;++i){
                    D3D12State::Command resolve;resolve.op=std::string_view{"ResolveSubresource"};
                    resolve.values={destination,load(parameters+std::uint64_t{i}*28+4,32),source,load(parameters+std::uint64_t{i}*28,32),format};
                    list.pass_end.push_back(std::move(resolve));
                }
            };
            D3D12State::Command targets;targets.op=std::string_view{"OMSetRenderTargets"};
            for(std::uint32_t i=0;i<count;++i){
                const auto item=arg(2)+std::uint64_t{i}*88;const auto entry=read_descriptor(load(item,64));const auto view=entry?entry->view():GraphicsView{};
                if(static_cast<std::uint32_t>(load(item+8,32))==2){D3D12State::Command clear;clear.op=std::string_view{"ClearRenderTargetView"};clear.values={load(item,64),0,0,0};clear.views.push_back(view);clear.data=bytes(item+16,16);list.commands.push_back(std::move(clear));}
                targets.views.push_back(view);ending(item+32);
            }
            const auto depth_handle=arg(3)?load(arg(3),64):0;
            if(depth_handle){
                const auto entry=read_descriptor(depth_handle);const auto view=entry?entry->view():GraphicsView{};
                const auto flags=(static_cast<std::uint32_t>(load(arg(3)+8,32))==2?1U:0U)|(static_cast<std::uint32_t>(load(arg(3)+32,32))==2?2U:0U);
                if(flags){D3D12State::Command clear;clear.op=std::string_view{"ClearDepthStencilView"};clear.values={depth_handle,flags,0,load(arg(3)+44,32)&0xffU};clear.views.push_back(view);clear.data=bytes(arg(3)+16,4);list.commands.push_back(std::move(clear));}
                targets.views.push_back(view);ending(arg(3)+56);ending(arg(3)+112);
            }
            targets.data={static_cast<std::uint8_t>(count),static_cast<std::uint8_t>(depth_handle?1:0)};
            list.commands.push_back(std::move(targets));return finish(0);
        }
        if(member=="EndRenderPass"){
            if(!list.in_pass){list.invalid_recording=true;return finish(0);}
            list.in_pass=false;for(auto& resolve:list.pass_end)list.commands.push_back(std::move(resolve));list.pass_end.clear();return finish(0);
        }
        // ID3D12GraphicsCommandList7::Barrier（Enhanced Barriers）：D3D12_BARRIER_GROUP 陣列（x64 16 位元組：Type、NumBarriers、
        // 指標），GLOBAL 16、TEXTURE 64、BUFFER 40 位元組一筆（前 16 位元組都是 SyncBefore／SyncAfter／AccessBefore／AccessAfter，
        // TEXTURE 再接 LayoutBefore／LayoutAfter）。layout 與資源狀態由後端資源追蹤處理，後端只需要區分「UAV 寫後讀寫排序」
        // 與「一般轉換」，與 ResourceBarrier 相同；因此錄成同一種 ResourceBarrier 命令，重播與段落邊界（ExecuteIndirect
        // 遮罩批次）共用。前後存取都含 UNORDERED_ACCESS（或 COMMON＝任何存取）且 layout 不變者記為 UAV 排序，其餘記為轉換。
        // bundle 內不可使用 barrier；類型無效或指標為空時錄製失敗（Close 回 E_INVALIDARG）。
        if(member=="Barrier"){
            const auto groups=u32(1);
            if(list.type==1 || groups>65536 || (groups && !arg(2))){list.invalid_recording=true;return finish(0);}
            const auto uav=[](std::uint32_t access){return access==0 || (access&0x10U)!=0;};
            // 貼圖項目另記下資源（values 索引 2 起），GLOBAL 記位元 2：追蹤中的清除據此得知何時必須生效（見 graphics_clear_tracked）。
            // TEXTURE 的 Flags 位元 0＝DISCARD：舊內容不保留，barrier 之後再錄一筆 DiscardResource。
            std::vector<std::uint64_t> discards;
            std::uint8_t kinds=0;D3D12State::Command command;command.op=std::string_view{"ResourceBarrier"};command.values={groups,arg(2)};
            for(std::uint32_t g=0;g<groups;++g){
                const auto group=arg(2)+std::uint64_t{g}*16;
                const auto type=static_cast<std::uint32_t>(load(group,32)),count=static_cast<std::uint32_t>(load(group+4,32));const auto items=load(group+8,64);
                if(type>2 || count>65536 || (count && !items)){list.invalid_recording=true;return finish(0);}
                const unsigned stride=type==0?16U:type==1?64U:40U;if(type==0 && count)kinds|=4;
                for(std::uint32_t i=0;i<count && (type==1 || (kinds&3)!=3);++i){
                    const auto item=items+std::uint64_t{i}*stride;
                    const auto before=static_cast<std::uint32_t>(load(item+8,32)),after=static_cast<std::uint32_t>(load(item+12,32));
                    const bool same_layout=type!=1 || load(item+16,32)==load(item+20,32);
                    kinds|=same_layout && uav(before) && uav(after)?1:2;if(type==1)command.values.push_back(load(item+24,64));
                    if(type==1 && (load(item+56,32)&1U) && !(after&0x10U))discards.push_back(load(item+24,64));
                }
            }
            if(kinds)command.data={kinds};
            list.commands.push_back(std::move(command));
            for(const auto resource:discards){D3D12State::Command discard;discard.op=std::string_view{"DiscardResource"};discard.values={resource,0};list.commands.push_back(std::move(discard));}
            return finish(0);
        }
        // ClearState(初始管線)：bundle 不可呼叫（Close 回失敗）；其餘在重播時把清單狀態重設為剛建立時的預設值。
        if(member=="ClearState" && list.type==1){list.invalid_recording=true;return finish(0);}
        D3D12State::Command command;command.op=member;command.values.reserve(service.arguments);
        for(unsigned i=1;i<service.arguments;++i)command.values.push_back(arg(i));
        // ClearRenderTargetView／ClearDepthStencilView 的矩形清單（D3D12_RECT，各 16 位元組）接在清除值之後；沒有矩形時清除整個 view。
        const auto clear_rects=[&](std::uint32_t count,std::uint64_t address){
            if(!count || !address)return;
            const auto list_bytes=bytes(address,std::size_t{std::min(count,4096U)}*16);command.data.insert(command.data.end(),list_bytes.begin(),list_bytes.end());};
        if(member=="SetComputeRoot32BitConstants" || member=="SetGraphicsRoot32BitConstants")command.data=bytes(arg(3),std::size_t{u32(2)}*4);
        // 診斷（X64ARM_TRACE_D3D12_PASS_STATS）：BeginEvent／SetMarker(Metadata, pData, Size) 的事件資料在錄製時複製（最多 192 位元組），傾印那一幀重播時列出名稱。
        else if((member=="BeginEvent" || member=="SetMarker") && d3d12_pass_stats().dir && arg(2) && u32(3)){try{command.data=bytes(arg(2),std::min<std::size_t>(u32(3),192));}catch(const std::exception&){}}
        else if(member=="SetDescriptorHeaps")for(std::uint32_t i=0;i<u32(1);++i)command.values.push_back(load(arg(2)+i*8,64));
        else if(member=="ResolveSubresourceRegion"){if(arg(7))command.data=bytes(arg(7),16);}
        else if(member=="CopyTextureRegion"){command.data=bytes(arg(1),48);const auto src=bytes(arg(5),48);command.data.insert(command.data.end(),src.begin(),src.end());if(arg(6)){const auto box=bytes(arg(6),24);command.data.insert(command.data.end(),box.begin(),box.end());}}
        else if(member=="CopyTiles"){
            // CopyTiles(分塊資源, 起點, 區域大小, 緩衝, 緩衝位移, 旗標)：起點與區域在錄製時複製（各 16 位元組）。
            if(!arg(2) || !arg(3)){list.invalid_recording=true;return finish(0);}
            command.data=bytes(arg(2),16);const auto size=bytes(arg(3),16);command.data.insert(command.data.end(),size.begin(),size.end());
        }
        else if(member=="WriteBufferImmediate"){
            // D3D12_WRITEBUFFERIMMEDIATE_PARAMETER 陣列（GPU 位址＋32 位元值，16 位元組一筆）在錄製時複製；
            // 模式陣列（DEFAULT／MARKER_IN／MARKER_OUT）在依序重播下語義相同，不另保存。
            if(!u32(1) || u32(1)>65536 || !arg(2)){list.invalid_recording=true;return finish(0);}
            command.data=bytes(arg(2),std::size_t{u32(1)}*16);
        }
        else if(member=="ClearUnorderedAccessViewUint" || member=="ClearUnorderedAccessViewFloat"){
            const auto entry=read_descriptor(arg(2));
            if(!entry || entry->type!=D3D12State::Descriptor::Type::Unordered || entry->resource!=arg(3) || u32(5)>65536 || (u32(5) && !arg(6))){list.invalid_recording=true;return finish(0);}
            command.views.push_back(entry->view());command.data=bytes(arg(4),16);
            if(u32(5)){const auto rects=bytes(arg(6),std::size_t{u32(5)}*16);command.data.insert(command.data.end(),rects.begin(),rects.end());}
        }
        else if(member=="SOSetTargets"){
            if(list.type!=0 || u32(1)>4 || u32(2)>4-u32(1)){list.invalid_recording=true;return finish(0);}
            command.data.resize(24*u32(2));
            if(arg(3) && !command.data.empty())memory.read(GuestAddress{arg(3)},command.data);
        }
        else if(member=="IASetVertexBuffers" || member=="IASetIndexBuffer"){
            const bool vertex=member=="IASetVertexBuffers";
            const auto address=arg(vertex?3:1);
            const auto count=vertex?u32(2):1U;
            command.values={vertex?u32(1):0U};
            if(address && count==1){
                std::array<std::uint64_t,2> view;
                memory.read(GuestAddress{address},{reinterpret_cast<std::uint8_t*>(view.data()),sizeof view});
                for(const auto word:view)command.values.push_back(word);
            }else if(address)command.data=bytes(address,std::size_t{count}*16);
        }
        else if(member=="ResourceBarrier"){
            // 記下 barrier 種類（D3D12_RESOURCE_BARRIER 每筆 32 位元組，Type 0 轉換、1 別名、2 UAV）：位元 0＝含 UAV、位元 1＝含轉換或別名、
            // 位元 2＝不限定資源（別名）。轉換的資源記在 values 索引 2 起：追蹤中的清除據此得知何時必須生效（見 graphics_clear_tracked）。
            // render pass 之間的同步由後端資源追蹤處理；運算 dispatch 之間依這些 barrier 排序（GraphicsStage::explicit_uav_order）。
            const auto count=std::min(u32(1),4096U);std::uint8_t kinds=0;
            if(u32(1)>count)kinds|=4;
            for(std::uint32_t i=0;i<count && arg(2);++i){
                const auto item=arg(2)+std::uint64_t{i}*32;const auto type=static_cast<std::uint32_t>(load(item,32));
                kinds|=type==2?1:type==1?6:2;if(type==0)command.values.push_back(load(item+8,64));
            }
            if(kinds)command.data={kinds};
        }
        else if(member=="RSSetViewports")command.data=bytes(arg(2),std::size_t{std::min(u32(1),16U)}*24);
        else if(member=="RSSetScissorRects")command.data=bytes(arg(2),std::size_t{std::min(u32(1),16U)}*16);
        else if(member=="OMSetBlendFactor"){if(arg(1))command.data=bytes(arg(1),16);else{const float one=1.0F;command.data.resize(16);for(unsigned i=0;i<4;++i)std::memcpy(command.data.data()+i*4,&one,4);}}
        else if(member=="OMSetRenderTargets"){
            // (count, handles, single_range, dsv)：單一範圍時 handles 指向第一個控制代碼。
            const auto count=std::min(u32(1),8U);command.data={static_cast<std::uint8_t>(count),static_cast<std::uint8_t>(arg(4)?1:0)};
            for(std::uint32_t i=0;i<count;++i){const auto handle=u32(3)?load(arg(2),64)+i*descriptor_size:load(arg(2)+i*8,64);const auto entry=read_descriptor(handle);command.views.push_back(entry?entry->view():GraphicsView{});}
            if(arg(4)){const auto entry=read_descriptor(load(arg(4),64));command.views.push_back(entry?entry->view():GraphicsView{});}
        }
        else if(member=="ClearRenderTargetView"){const auto entry=read_descriptor(arg(1));command.views.push_back(entry?entry->view():GraphicsView{});command.data=bytes(arg(2),16);clear_rects(u32(3),arg(4));}
        else if(member=="ClearDepthStencilView"){
            // x64：Depth 為第 4 個參數，以 XMM3 傳遞。
            const auto entry=read_descriptor(arg(1));command.views.push_back(entry?entry->view():GraphicsView{});command.data.assign(state.xmm[3].begin(),state.xmm[3].begin()+4);clear_rects(u32(5),arg(6));
        }
        // 寫入 CPU 讀回資源的複製與查詢解析：記下目的，提交排入時標上序號，讓 Map 等到該批重播完成。
        {
            std::uint64_t destination{};
            if(member=="CopyBufferRegion" || member=="CopyResource")destination=arg(1);
            else if(member=="CopyTextureRegion")destination=load(arg(1),64);
            else if(member=="CopyTiles" && (u32(6)&4))destination=arg(4); // SWIZZLED_TILED_RESOURCE_TO_LINEAR_BUFFER
            else if(member=="ResolveQueryData")destination=arg(5);
            if(destination)if(const auto target=bridge.resources.find(destination);target!=bridge.resources.end() && target->second.reads_back())list.readback_targets.push_back(destination);
        }
        list.commands.push_back(std::move(command));return finish(0);
    }
    if(kind==Kind::Queue){
        if(member=="GetTimestampFrequency"){
            // 與 EndQuery(TIMESTAMP) 使用同一時基：後端的 GPU 時間戳與不支援時的宿主備援都以奈秒回報（GraphicsTimestamp 預設頻率），
            // 頻率是常數，不取樣。原本每次呼叫都取一次 GPU 時間戳，等 GPU 做完全部在途工作（RE8 每幀一次、每次約 5 ms）。
            if(!arg(1))return finish(pointer_error);
            store(arg(1),64,GraphicsTimestamp{}.frequency);return finish(ok);
        }
        if(member=="GetClockCalibration"){
            // GPU 與 CPU 時鐘同一時刻的配對取樣：GPU 值與 GetTimestampFrequency／TIMESTAMP 查詢同一時基，
            // CPU 值為 QueryPerformanceCounter 的計數（10 MHz）。後端沒有免提交的時鐘時退回同步取樣一次。
            if(!arg(1) || !arg(2))return finish(pointer_error);
            std::optional<std::uint64_t> gpu;
            try{gpu=native.graphics_gpu_clock();if(!gpu)gpu=native.graphics_timestamp().ticks;}catch(const std::exception&){gpu.reset();}
            if(!gpu)return finish(fail);
            const auto cpu=runtime_.host_clock?detail::monotonic_ticks():runtime_.clock_ticks;
            store(arg(1),64,*gpu);store(arg(2),64,cpu);return finish(ok);
        }
        // PIX 事件與標記：沒有附加擷取工具時沒有可觀察效果（命令清單版在重播時同樣略過）。
        if(member=="SetMarker" || member=="BeginEvent" || member=="EndEvent")return finish(0);
        // ID3D12CommandQueue1：行程內優先序（NORMAL／HIGH）與全域優先序（IDLE、DEFAULT、NORMAL_0、SOFT_REALTIME_0～13、HARD_REALTIME）。
        // 即時等級需要提高排程優先權的權限，一般程序回 E_ACCESSDENIED；其餘值 E_INVALIDARG。設定值逐佇列保存並由 Get 回讀。
        if(member=="SetProcessPriority" || member=="SetGlobalPriority"){
            const auto value=u32(1);auto& priority=bridge.queue_priorities[self];
            if(member=="SetProcessPriority"){if(value>1)return finish(invalid);priority.first=value;return finish(ok);}
            if(value>32 || (value>2 && value<18))return finish(invalid);
            if(value>=18)return finish(0x80070005U);
            priority.second=value;return finish(ok);
        }
        if(member=="GetProcessPriority" || member=="GetGlobalPriority"){
            if(!arg(1))return finish(pointer_error);
            const auto found_priority=bridge.queue_priorities.find(self);
            const auto value=found_priority==bridge.queue_priorities.end()?(member=="GetProcessPriority"?0U:1U):
                (member=="GetProcessPriority"?found_priority->second.first:found_priority->second.second);
            store(arg(1),32,value);return finish(ok);
        }
        if(member=="GetDesc"){if(arg(1)){store(arg(1),32,bridge.queues.at(self));store(arg(1)+4,32,0);store(arg(1)+8,32,0);store(arg(1)+12,32,0);}return finish(arg(1));}
        if(member=="UpdateTileMappings" || member=="CopyTileMappings"){
            // UpdateTileMappings(resource, 區域數, 起點[], 大小[], heap, 範圍數, 範圍旗標[], heap 起點[], 範圍磚數[], 旗標)；
            // CopyTileMappings(目的, 目的起點, 來源, 來源起點, 區域大小, 旗標)。兩者都是佇列命令：客體可見的對映狀態立即更新，
            // GPU 端的對映排在本佇列先前提交的工作之後（有非同步提交執行緒時排入同一序列）。無效參數依 D3D12 執行階段丟棄該次呼叫。
            const bool copy=member=="CopyTileMappings";
            const auto target_found=bridge.resources.find(arg(1));
            if(target_found==bridge.resources.end() || !target_found->second.reserved){report("Queue."+std::string(member)+"：非保留資源");return finish(0);}
            auto& target=target_found->second;const auto layout=d3d12_tile_layout(target);
            const auto region=[&](const D3D12TileLayout& l,std::uint64_t coordinate_at,std::uint64_t size_at,std::vector<std::uint32_t>& out){
                return d3d12_region_tiles(l,coordinate_at?bytes(coordinate_at,16):std::vector<std::uint8_t>{},size_at?bytes(size_at,16):std::vector<std::uint8_t>{},out);};
            // 最終動作依 heap 分批：heap 物件 → (整體磚序號 → heap 磚／解除對映)。解除對映不需要 heap，放在 0 這一批。
            std::map<std::uint64_t,std::map<std::uint32_t,std::optional<std::uint64_t>>> actions;
            const auto heap_of=[&](std::uint64_t object)->D3D12State::MemoryHeap*{
                const auto found_heap=bridge.memory_heaps.find(object);if(found_heap==bridge.memory_heaps.end())return nullptr;auto& heap=found_heap->second;
                // 分塊資源對映到 GPU 專用的 heap（DEFAULT、CPU 不可存取的 CUSTOM）；關閉 placed 別名時這裡才配置後端 heap。
                // 保留緩衝也可對映到 UPLOAD 堆積（CPU 寫、GPU 讀）：後端磚對映到此堆積的 GPU 影子記憶體（UPLOAD 堆積的 placed 資源走
                // CPU 後備，不使用 gpu 欄位），內容於 GPU 使用前從客體記憶體上傳（gpu_resource_of 的 cpu_tiles）。貼圖磚的版面不透明，
                // CPU 無法直接寫入，不接受；READBACK 與 CPU 可見的 CUSTOM 堆積需要 GPU 寫入後回寫，尚未支援。
                const bool upload=heap.cpu && heap.type==2 && target.dimension==1;
                if(!upload && (heap.cpu || !(heap.type==1 || (heap.type==4 && heap.cpu_page<=1))))return nullptr;
                if(!heap.gpu){std::uint32_t flags;std::memcpy(&flags,heap.desc.data()+40,4);heap.gpu=native.graphics_heap(heap.size,!(flags&0x1000U));}
                return heap.gpu?&heap:nullptr;
            };
            if(!copy){
                const auto regions=u32(2),ranges=u32(6);const auto coordinates=arg(3),sizes=arg(4),heap_object=arg(5),flags_at=arg(7),offsets_at=arg(8),counts_at=arg(9);
                if(!coordinates && regions>1){report("Queue.UpdateTileMappings：區域起點為空");return finish(0);}
                std::vector<std::uint32_t> sequence;
                // 起點與大小陣列都為 NULL（此時區域數須為 1）：區域是整個資源的全部磚（含所有子資源與 mip 尾段），不是單一磚。
                // 只給起點、不給大小時才是每個區域 1 塊磚。FINAL FANTASY VII REBIRTH 以這種形式一次對映／解除對映整個保留緩衝；
                // 原本只處理第 0 塊磚，其餘磚一直未對映、寫入被丟棄，叢集資料讀到 0（地形與大部分場景幾何消失）。
                if(regions==1 && !coordinates && !sizes){sequence.resize(layout.total);std::iota(sequence.begin(),sequence.end(),std::uint32_t{0});}
                else for(std::uint32_t i=0;i<regions;++i)if(!region(layout,coordinates?coordinates+16ULL*i:0,sizes?sizes+16ULL*i:0,sequence)){report("Queue.UpdateTileMappings：區域超出資源");return finish(0);}
                // 範圍全為 NULL／SKIP 時不需要 heap（D3D12 允許此時的 heap 參數不使用）；只有實際對映到 heap 的範圍才要求 heap 有效，
                // 失敗時診斷寫明原因（非 heap 物件、CPU 可存取的 heap、後端配置失敗）。
                D3D12State::MemoryHeap* heap=nullptr;std::string heap_problem;
                if(heap_object && !(heap=heap_of(heap_object))){
                    const auto found_heap=bridge.memory_heaps.find(heap_object);
                    if(found_heap==bridge.memory_heaps.end())heap_problem="非 heap 物件";
                    else if(const auto& h=found_heap->second;h.cpu || !(h.type==1 || (h.type==4 && h.cpu_page<=1)))
                        heap_problem="CPU 可存取（type "+std::to_string(h.type)+"、page "+std::to_string(h.cpu_page)+(h.type==2?"、貼圖":"")+"）";
                    else heap_problem="後端配置失敗（"+std::to_string(found_heap->second.size)+" bytes）";
                }
                std::size_t next=0;
                for(std::uint32_t j=0;j<ranges && next<sequence.size();++j){
                    const auto flag=flags_at?static_cast<std::uint32_t>(load(flags_at+4ULL*j,32)):0U;
                    const auto count=counts_at?static_cast<std::uint32_t>(load(counts_at+4ULL*j,32)):static_cast<std::uint32_t>(ranges==1?sequence.size():0);
                    const auto offset=offsets_at?static_cast<std::uint64_t>(load(offsets_at+4ULL*j,32)):0;
                    if(!(flag&3) && !heap){report(heap_problem.empty()?"Queue.UpdateTileMappings：缺少 heap":"Queue.UpdateTileMappings：heap 無效："+heap_problem);return finish(0);}
                    if(!(flag&3) && (offset+((flag&4)?1:count))*65536>heap->size){report("Queue.UpdateTileMappings：heap 範圍越界");return finish(0);}
                    for(std::uint32_t k=0;k<count && next<sequence.size();++k,++next){
                        const auto tile=sequence[next];
                        if(flag&2)continue; // SKIP：保留原對映
                        for(auto& [object,batch]:actions)if(object)batch.erase(tile);
                        if(flag&1){actions[0][tile]=std::nullopt;continue;} // NULL：解除對映
                        actions[0].erase(tile);actions[heap_object][tile]=(flag&4)?offset:offset+k; // REUSE_SINGLE_TILE：全部對到同一磚
                    }
                }
            }else{
                const auto source_found=bridge.resources.find(arg(3));
                if(!arg(2) || !arg(4) || source_found==bridge.resources.end() || !source_found->second.reserved){report("Queue.CopyTileMappings：參數無效");return finish(0);}
                const auto& source=source_found->second;const auto source_layout=d3d12_tile_layout(source);
                std::vector<std::uint32_t> from,to;
                if(!region(source_layout,arg(4),arg(5),from) || !region(layout,arg(2),arg(5),to) || from.size()!=to.size()){report("Queue.CopyTileMappings：區域超出資源");return finish(0);}
                for(std::size_t i=0;i<from.size();++i){
                    for(auto& [object,batch]:actions)batch.erase(to[i]);
                    if(const auto mapped=source.reserved->tiles.find(from[i]);mapped!=source.reserved->tiles.end() && heap_of(mapped->second.first))actions[mapped->second.first][to[i]]=mapped->second.second;
                    else actions[0][to[i]]=std::nullopt;
                }
            }
            // heap 磚換手：這次對映到的 heap 磚若仍被另一個保留緩衝（或同一緩衝的另一塊磚）對映著，真實的分塊對映會讓兩者共用內容
            //（FINAL FANTASY VII REBIRTH 走動時以此把實例／meshlet 資料池搬到新緩衝；缺少時新緩衝是空的，一批植被時有時無）。
            // 記下來源交給後端依命令順序處理。診斷 X64ARM_TRACE_D3D12_TILE_REUSE=1 列出換手與累計次數。
            auto update=std::make_shared<D3D12State::TileUpdate>();update->resource=target.gpu;
            {
                static const bool reuse_trace=std::getenv("X64ARM_TRACE_D3D12_TILE_REUSE")!=nullptr;static std::atomic<std::uint64_t> counts[5]{},printed{};
                counts[copy?4:3].fetch_add(1,std::memory_order_relaxed);
                for(const auto& [object,batch]:actions){if(!object)continue;
                    for(const auto& [tile,heap_tile]:batch){if(!heap_tile)continue;
                        auto& holder=bridge.tile_holders[{object,*heap_tile}];
                        if(holder.first && (holder.first!=arg(1) || holder.second!=tile)){
                            const auto old=bridge.resources.find(holder.first);bool live=false;
                            if(old!=bridge.resources.end() && old->second.reserved)if(const auto mapped=old->second.reserved->tiles.find(holder.second);mapped!=old->second.reserved->tiles.end())live=mapped->second.first==object && mapped->second.second==*heap_tile;
                            if(live && old->second.gpu && target.gpu && target.dimension==1 && old->second.dimension==1)update->aliases.push_back({tile,old->second.gpu,holder.second,holder.first,old->second.reserved->host_capable});
                            if(reuse_trace){counts[live?0:old!=bridge.resources.end()?1:2].fetch_add(1,std::memory_order_relaxed);
                                if(printed.fetch_add(1,std::memory_order_relaxed)<40)std::fprintf(stderr,"[d3d12_tile_reuse] %s heap=%llx 磚=%llu 原 資源=%llx 磚=%u（%s） 新 資源=%llx 磚=%u\n",std::string(member).c_str(),static_cast<unsigned long long>(object),static_cast<unsigned long long>(*heap_tile),
                                    static_cast<unsigned long long>(holder.first),holder.second,live?"仍對映":old!=bridge.resources.end()?"已解除":"資源已釋放",static_cast<unsigned long long>(arg(1)),tile);}
                        }
                        holder={arg(1),tile};
                    }}
                if(reuse_trace && !((counts[3].load()+counts[4].load())%500))std::fprintf(stderr,"[d3d12_tile_reuse] 累計 Update=%llu Copy=%llu 換手：原持有者仍對映=%llu 已解除=%llu 資源已釋放=%llu\n",static_cast<unsigned long long>(counts[3].load()),static_cast<unsigned long long>(counts[4].load()),
                    static_cast<unsigned long long>(counts[0].load()),static_cast<unsigned long long>(counts[1].load()),static_cast<unsigned long long>(counts[2].load()));
            }
            // UPLOAD 堆積的磚變動（舊或新對映在 UPLOAD 堆積）交給提交執行緒，與 GPU 端對映同序更新 cpu_tiles。
            const auto upload_heap=[&](std::uint64_t object)->const D3D12State::MemoryHeap*{
                if(!object)return nullptr;const auto h=bridge.memory_heaps.find(object);return h!=bridge.memory_heaps.end() && h->second.cpu && h->second.type==2?&h->second:nullptr;};
            update->object=arg(1);
            const auto mapped_before=target.reserved->tiles.size();
            // 磚對映到的宿主分頁：UPLOAD 堆積用它的零複製分頁，GPU 專用堆積在這裡第一次建立。
            const auto host_page=[&](std::uint64_t object,std::uint64_t tile)->D3D12State::TileStorage::HostTile{
                auto& heap=bridge.memory_heaps.at(object);const auto at=tile*65536;
                if(heap.cpu){if(!heap.host || at+65536>heap.host_bytes.size())return {};return {heap.host_bytes.data()+at,heap.host};}
                if(!heap.tile_pages)heap.tile_pages=d3d12_host_pages(static_cast<std::size_t>((heap.size+65535)&~UINT64_C(65535)));
                if(!heap.tile_pages)return {};
                return {static_cast<std::uint8_t*>(heap.tile_pages.get())+at,heap.tile_pages};
            };
            update->host_capable=target.reserved->host_capable;
            for(const auto& [object,batch]:actions){
                if(batch.empty())continue;
                const auto* const upload=upload_heap(object);
                for(const auto& [tile,heap_tile]:batch){
                    if(update->host_capable){
                        update->host_tiles.emplace_back(tile,object && heap_tile?host_page(object,*heap_tile):D3D12State::TileStorage::HostTile{});
                        if(object && heap_tile && !update->host_tiles.back().second.at)update->host_failed=true;
                    }
                    const auto old=target.reserved->tiles.find(tile);const bool old_upload=old!=target.reserved->tiles.end() && upload_heap(old->second.first);
                    if(upload || old_upload)update->cpu_tiles.emplace_back(tile,upload && heap_tile?upload->cpu+*heap_tile*65536:0);
                    // 對映到非 UPLOAD 堆積的磚數（磚別名的條件之一，見 TileStorage::tile_alias）。
                    if(target.dimension==1){
                        if(old!=target.reserved->tiles.end() && !old_upload && target.reserved->other_tiles)--target.reserved->other_tiles;
                        if(heap_tile && !upload)++target.reserved->other_tiles;
                    }
                    if(heap_tile)target.reserved->tiles[tile]={object,*heap_tile};else target.reserved->tiles.erase(tile);
                }
                update->batches.emplace_back(object?bridge.memory_heaps.at(object).gpu:nullptr,d3d12_tile_operations(layout,batch));
            }
            for(const auto& [heap,operations]:update->batches)for(const auto& o:operations)
                trace("[d3d12_tiles] %s level=%u slice=%u origin=%u,%u,%u size=%u,%u,%u heap=%llu map=%d submitter=%d\n",std::string(member).c_str(),o.level,o.slice,o.origin[0],o.origin[1],o.origin[2],o.size[0],o.size[1],o.size[2],
                      static_cast<unsigned long long>(o.heap_tile),o.map?1:0,d3d12_submitter_?1:0);
            update->other_tiles=target.reserved->other_tiles;
            if(d3d12_memory_trace_enabled() && target.dimension==1){
                const auto after=target.reserved->tiles.size();
                std::string key=!after?(mapped_before?"全部解除":"維持未對映"):!mapped_before?"第一次對映":after>mapped_before?"增加":after<mapped_before?"減少":"改對映";
                key+=target.reserved->viewed?" 已有檢視":" 尚無檢視";d3d12_tile_event(std::move(key));
            }
            if(update->batches.empty() && update->aliases.empty() && update->cpu_tiles.empty())return finish(0);
            if(d3d12_submitter_){
                D3D12Submitter::Job job;job.arguments={self,0,0,0};job.method=&d3d12_tile_method;job.tiles=std::move(update);
                d3d12_enqueue(*d3d12_submitter_,std::move(job),false);
            }else apply_tile_update(*update);
            return finish(0);
        }
        if(member=="ApplyTileMappings"){
            if(submit_job && submit_job->tiles)apply_tile_update(*submit_job->tiles);
            return finish(0);
        }
        if(member=="Wait" && submit_job){
            // 重播到這個 Wait（被等的 Signal 已重播）。共用的 Metal 佇列依提交順序執行，只有獨立上傳通道的工作要另外排序：
            // 複製佇列等的值 GPU 還沒到達時，先記下，到達前改走共用佇列；其他佇列等用過通道的 fence 時，之後的命令等通道完成。
            const auto fence=submit_job->fence;if(!fence || fence->value.load(std::memory_order_acquire)>=arg(2))return finish(ok);
            if(submit_job->copy_queue)bridge.queue_states[self].lane_blocks.emplace_back(fence,arg(2));
            if(fence->upload_lane.load(std::memory_order_acquire))
                if(const auto parent=bridge.devices.find(found->second.device);parent!=bridge.devices.end() && parent->second.native)parent->second.native->graphics_upload_order();
            return finish(ok);
        }
        if(member=="Wait"){
            const auto found_fence=bridge.fences.find(arg(1));
            if(found_fence==bridge.fences.end() || bridge.objects.at(arg(1)).device!=found->second.device)return finish(invalid);
            auto fence=found_fence->second;
            if(d3d12_order_trace())std::fprintf(stderr,"d3d12_order Wait呼叫 佇列=%llx fence=%llx 值=%llu 目前=%llu\n",static_cast<unsigned long long>(self),static_cast<unsigned long long>(arg(1)),
                static_cast<unsigned long long>(arg(2)),static_cast<unsigned long long>(fence->value.load(std::memory_order_acquire)));
            if(fence->value.load(std::memory_order_acquire)>=arg(2))return finish(ok);
            // Queue.Wait 是 GPU 端的佇列間順序：之後提交到本佇列的工作要排在該 fence 值之後執行，不是要 CPU 等 GPU 做完。
            // Metal 的命令佇列依提交順序執行，所以被等待的 Signal 一旦已依序重播（它之前的工作都已提交），本佇列後續工作接著提交
            // 就滿足順序；不必等 GPU 完成。原本等到 GPU 完成才放行，每幀跨佇列 Wait 的程式無法讓編碼與 GPU 重疊
            // （電馭叛客 720p：GPU 16 ms＋編碼約 20 ms 變成串行 36 ms，約 27 FPS；11-17 沒有這項等待時約 50）。
            // 客體可見的完成值（GetCompletedValue／SetEventOnCompletion）仍以 GPU 完成為準。X64ARM_D3D12_WAIT_SUBMITTED=0 恢復等 GPU 完成。
            // 例外是獨立上傳通道（複製佇列）：它不在共用佇列的提交順序內，等待要排進提交執行緒處理。
            const auto queue_type=bridge.queues.find(self);const bool copy_queue=d3d12_upload_lane_enabled() && queue_type!=bridge.queues.end() && queue_type->second==3;
            const auto in_order=[&]{return d3d12_wait_submitted() && fence->submitted.load(std::memory_order_acquire)>=arg(2);};
            if(in_order() && !copy_queue && !fence->upload_lane.load(std::memory_order_acquire))return finish(ok);
            d3d12_start_submitter(memory);if(!d3d12_submitter_)return finish(no_memory);
            auto ready=std::make_shared<std::atomic<bool>>(false);
            {
                const std::lock_guard wait_lock(d3d12_submitter_->mutex);
                // 與提交執行緒的 Signal 重播在同一把鎖內核對，避免剛好錯過。
                if(!in_order())fence->waits.emplace_back(arg(2),ready);
                else if(copy_queue || fence->upload_lane.load(std::memory_order_acquire))ready->store(true,std::memory_order_release);
                else return finish(ok);
            }
            D3D12Submitter::Job job;job.arguments={self,arg(1),arg(2),0};job.method=&d3d12_wait_method;
            job.fence=std::move(fence);job.dependency=std::move(ready);job.copy_queue=copy_queue;
            d3d12_enqueue(*d3d12_submitter_,std::move(job),false);return finish(ok);
        }
        if(member=="Signal"){
            const auto found_fence=bridge.fences.find(arg(1));
            auto fence=submit_job?submit_job->fence:found_fence==bridge.fences.end()?nullptr:found_fence->second;
            if(!fence || (!submit_job && bridge.objects.at(arg(1)).device!=found->second.device))return finish(invalid);
            if(!submit_job){auto seen=fence->requested.load(std::memory_order_relaxed);while(seen<arg(2) && !fence->requested.compare_exchange_weak(seen,arg(2),std::memory_order_relaxed)){}}
            if(d3d12_order_trace())std::fprintf(stderr,"d3d12_order Signal%s 佇列=%llx fence=%llx 值=%llu\n",submit_job?"重播":"呼叫",static_cast<unsigned long long>(self),
                static_cast<unsigned long long>(arg(1)),static_cast<unsigned long long>(arg(2)));
            trace_d3d12_fence(submit_job?"queue_signal_apply":"queue_signal_enqueue",arg(1),arg(2),
                fence->value.load(std::memory_order_acquire),self);
            // 重播到這個 Signal：它之前的工作都已依序提交，記錄已提交值並放行等這個值的 Queue.Wait（見 Queue.Wait 的說明）。
            if(submit_job && d3d12_submitter_ && d3d12_wait_submitted()){
                {
                    const std::lock_guard wait_lock(d3d12_submitter_->mutex);
                    // 先標記通道再發布已提交值：看到 submitted 的等待端一定也看到標記。
                    if(const auto lane=bridge.queue_states.find(self);lane!=bridge.queue_states.end() && lane->second.lane_used)fence->upload_lane.store(true,std::memory_order_release);
                    if(fence->submitted.load(std::memory_order_relaxed)<arg(2))fence->submitted.store(arg(2),std::memory_order_release);
                    for(const auto& item:fence->waits)if(item.first<=arg(2))item.second->store(true,std::memory_order_release);
                }
                d3d12_submitter_->wake.notify_one();d3d12_submitter_->idle.notify_all();
            }
            // 非同步提交：排在前面的重播之後，由提交執行緒掛上完成旗標並只登記通知（由客體端輪詢套用、觸發事件）。
            if(!submit_job && d3d12_submitter_){
                D3D12Submitter::Job job;job.arguments={self,arg(1),arg(2),0};job.method=&d3d12_signal_method;
                job.fence=fence;
                d3d12_enqueue(*d3d12_submitter_,std::move(job),false);return finish(ok);
            }
            // 佇列仍有未完成的提交（或待讀回、或更早的待完成訊號）：登記，GPU 完成後才生效，維持訊號順序。
            auto& queue_state=bridge.queue_states[self];
            const bool outstanding=(queue_state.done && !queue_state.done->load(std::memory_order_acquire)) || !queue_state.readbacks.empty();
            // 非同步時間戳的補正寫入：未就緒者保留暫定值（命令緩衝失敗等情況）。
            const auto apply_timestamps=[](GuestMemory& target,const std::vector<D3D12State::TimestampWrite>& writes){
                for(const auto& write:writes)for(std::size_t i=0;i<write.futures.size();++i)
                    if(const auto& future=write.futures[i];future && future->done.load(std::memory_order_acquire))
                        try{target.store(GuestAddress{write.address+i*8},64,future->value.ticks);}catch(const MemoryFault&){}
            };
            if(outstanding || !gpu_signals_.empty() || submit_job){
                auto readbacks=std::move(queue_state.readbacks);queue_state.readbacks.clear();
                auto timestamps=std::move(queue_state.timestamp_writes);queue_state.timestamp_writes.clear();
                const bool state_only=readbacks.empty() && timestamps.empty();
                queue_gpu_signal(memory,queue_state.done,self,[this,readbacks=std::move(readbacks),timestamps=std::move(timestamps),apply_timestamps,fence,fence_id=arg(1),value=arg(2)](GuestMemory& target){
                    apply_timestamps(target,timestamps);
                    if(!d3d12_)return;auto& state=*d3d12_;
                    // 先讀回 GPU 寫入的 READBACK 資源，再讓 fence 達到門檻（客體看到完成時資料已就緒）。
                    for(const auto object:readbacks){
                        const auto found=state.resources.find(object);if(found==state.resources.end() || !found->second.cpu || !found->second.gpu || found->second.host_shared)continue;
                        const auto owner=state.objects.find(object);if(owner==state.objects.end())continue;const auto device=state.devices.find(owner->second.device);if(device==state.devices.end())continue;
                        try{
                            const auto data=device->second.native->graphics_read(GraphicsView{found->second.gpu});auto& r=found->second;
                            target.write(GuestAddress{r.cpu},std::span<const std::uint8_t>(data).first(std::min<std::size_t>(data.size(),static_cast<std::size_t>(r.width))));
                        }catch(const std::exception& error){runtime_.module_events.push_back(std::string("d3d12_note=非同步讀回失敗：")+error.what());}
                    }
                    d3d12_complete_fence(*fence,runtime_,d3d12_submitter_.get(),fence_id,value);
                },!submit_job,state_only,[this,fence,value=arg(2)]{return gpu_event_undelivered(fence->delivery,fence->events,value);});
                return finish(ok);
            }
            apply_timestamps(memory,queue_state.timestamp_writes);queue_state.timestamp_writes.clear();
            d3d12_signal_fence(memory,arg(1),arg(2));return finish(ok);
        }
        if(member=="ExecuteCommandLists"){
            // 命令名稱比對用 string_view 字面值：長度在編譯期已知，長度不同直接判否（原本每次比對都先算字面長度，重播取樣約 8%）。
            using namespace std::string_view_literals;
            // 客體呼叫：取各命令清單的提交快照；有提交執行緒時排入後即返回（不取圖形鎖，可在 worker 上執行），
            // 由提交執行緒以同一方法重播（submit_job）。沒有提交執行緒時照舊在呼叫端重播。
            std::vector<std::shared_ptr<const D3D12State::Program>> programs;
            if(submit_job)programs=std::move(submit_job->programs);
            else for(std::uint32_t l=0;l<u32(1);++l){
                const auto submitted_list=bridge.lists.find(load(arg(2)+l*8,64));if(submitted_list==bridge.lists.end())continue;auto& list=submitted_list->second;
                if(!list.submitted){
                    d3d12_drain_recording(memory,list);
                    list.submitted=std::make_shared<const D3D12State::Program>(D3D12State::Program{list.type,std::move(list.commands),std::move(list.callbacks),std::move(list.readback_targets)});
                    list.commands.clear();list.callbacks.clear();list.readback_targets.clear();
                }
                programs.push_back(list.submitted);
            }
            if(!submit_job && d3d12_order_trace())std::fprintf(stderr,"d3d12_order Execute呼叫 佇列=%llx 種類=%u 清單=%zu 命令=%zu\n",static_cast<unsigned long long>(self),programs.empty()?~0U:programs.front()->type,programs.size(),
                std::accumulate(programs.begin(),programs.end(),std::size_t{},[](std::size_t sum,const auto& program){return sum+program->commands.size();}));
            // 複製佇列的清單內容（同一診斷）：各命令的種類、資源類型與大小，用來判斷可否走獨立複製通道。
            if(!submit_job && d3d12_order_trace() && !programs.empty() && programs.front()->type==3){
                std::string text;
                const auto describe_copy=[&](std::uint64_t object){const auto found=bridge.resources.find(object);if(found==bridge.resources.end())return std::string("?");const auto& r=found->second;
                    return std::string(r.dimension==1?"B":"T")+(r.cpu?"c":"")+(r.gpu?"g":"")+(r.reserved?"r":"")+(r.host_shared?"h":"");};
                for(const auto& program:programs)for(const auto& c:program->commands){
                    text+=" ";text+=c.op;
                    if(c.op=="CopyBufferRegion"sv && c.values.size()>=5)text+=":"+describe_copy(c.values[0])+"<"+describe_copy(c.values[2])+":"+std::to_string(c.values[4]);
                    else if(c.op=="CopyResource"sv && c.values.size()>=2)text+=":"+describe_copy(c.values[0])+"<"+describe_copy(c.values[1]);
                    else if(c.op=="CopyTextureRegion"sv && c.data.size()>=96){std::uint64_t dst=0,src=0;std::memcpy(&dst,c.data.data(),8);std::memcpy(&src,c.data.data()+48,8);text+=":"+describe_copy(dst)+"<"+describe_copy(src);}
                    if(text.size()>400)break;
                }
                std::fprintf(stderr,"d3d12_order Copy清單 佇列=%llx%s\n",static_cast<unsigned long long>(self),text.c_str());
            }
            // fence 等待追蹤：E＝客體呼叫 ExecuteCommandLists，X＝提交執行緒開始重播（佇列、清單數）。
            if(auto* wait_trace=d3d12_fence_wait_trace()){static std::mutex trace_mutex;const std::lock_guard trace_lock(trace_mutex);
                std::fprintf(wait_trace,"%s %.6f %llx %zu %llu\n",submit_job?"X":"E",d3d12_trace_seconds(),static_cast<unsigned long long>(self),programs.size(),
                    static_cast<unsigned long long>(submit_job?0:threads_.current));std::fflush(wait_trace);}
            if(!submit_job && d3d12_submitter_){
                D3D12Submitter::Job job;job.arguments={self,0,0,0};job.method=&d3d12_execute_method;job.programs=std::move(programs);
                std::vector<std::uint64_t> readbacks;for(const auto& program:job.programs)readbacks.insert(readbacks.end(),program->readback_targets.begin(),program->readback_targets.end());
                if(graphics_guard.owns_lock())graphics_guard.unlock(); // 佇列滿時等提交執行緒，它需要圖形鎖。
                const auto ticket=d3d12_enqueue(*d3d12_submitter_,std::move(job),true);
                for(const auto object:readbacks)if(const auto target=bridge.resources.find(object);target!=bridge.resources.end()){
                    const std::lock_guard lock(bridge.resource_lock(object));target->second.submit_ticket=std::max(target->second.submit_ticket,ticket);}
                return finish(0);
            }
            if(trace_frame_draws){
                std::string sizes;for(const auto& program:programs)sizes+=std::to_string(program->commands.size())+",";
                std::fprintf(stderr,"[d3d12_exec] t=%.3f 佇列=%llx 清單=%zu 命令數=%s 累計直接=%llu\n",std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(),
                    static_cast<unsigned long long>(self),programs.size(),sizes.c_str(),static_cast<unsigned long long>(frame_draws[0].load(std::memory_order_relaxed)));
            }
            // 診斷（X64ARM_D3D12_UPLOAD_RACE=1，預設關閉）：重播時記下每個 CBV 所指客體上傳記憶體前 256 位元組的雜湊，
            // 連同該次提交的 GPU 完成旗標成一批；之後每次重播開頭重新雜湊——完成旗標仍為假而內容已變，即「GPU 尚未執行完，
            // 客體已改寫被引用的上傳範圍」。用來判定畫面上物件位置錯亂是否來自客體提早重用每幀常數區。只在重播端（提交執行緒）讀寫。
            struct UploadRaceSample {std::uint64_t address{};std::uint32_t size{};std::uint64_t hash{};};
            struct UploadRaceBatch {std::shared_ptr<const std::atomic<bool>> done;std::vector<UploadRaceSample> samples;std::uint64_t sequence{},frame{};bool reported{};};
            static const bool upload_race=[] {const auto* text=std::getenv("X64ARM_D3D12_UPLOAD_RACE");return text && std::string_view(text)=="1";}();
            static std::deque<UploadRaceBatch> race_batches;static std::uint64_t race_sequence=0,race_totals[5]{};
            std::vector<UploadRaceSample> race_samples;
            const auto race_hash=[&](std::uint64_t address,std::uint32_t size)->std::optional<std::uint64_t>{
                try{const auto data=bytes(address,size);std::uint64_t h=UINT64_C(1469598103934665603);for(const auto b:data)h=(h^b)*UINT64_C(1099511628211);return h;}
                catch(const std::exception&){return std::nullopt;}
            };
            if(upload_race){
                ++race_sequence;
                for(auto it=race_batches.begin();it!=race_batches.end();){
                    const bool finished=!it->done || it->done->load(std::memory_order_acquire); // 先讀旗標再雜湊：旗標為假時看到的改寫必定早於完成。
                    std::uint32_t changed=0;std::uint64_t first_changed=0;
                    for(const auto& sample:it->samples)if(const auto now=race_hash(sample.address,sample.size);now && *now!=sample.hash){if(!changed)first_changed=sample.address;++changed;}
                    if(!finished && changed && !it->reported){
                        it->reported=true;++race_totals[1];race_totals[3]+=changed;
                        if(race_totals[1]<=40)std::fprintf(stderr,"[d3d12_upload_race] 在途改寫 批次=%llu（落後 %llu 次提交、幀 %llu→%llu） 樣本=%zu 已變=%u 首個位址=%llx\n",static_cast<unsigned long long>(it->sequence),
                            static_cast<unsigned long long>(race_sequence-it->sequence),static_cast<unsigned long long>(it->frame),static_cast<unsigned long long>(d3d12_scene_frames().load(std::memory_order_relaxed)),it->samples.size(),changed,static_cast<unsigned long long>(first_changed));
                    }
                    if(finished){++race_totals[0];race_totals[2]+=it->samples.size();if(!it->reported)race_totals[4]+=changed;it=race_batches.erase(it);}else ++it;
                }
                if(!(race_sequence%600))std::fprintf(stderr,"[d3d12_upload_race] 累計 完成批次=%llu 在途改寫批次=%llu 樣本=%llu 在途已變樣本=%llu 完成時已變樣本=%llu 待完成=%zu\n",static_cast<unsigned long long>(race_totals[0]),
                    static_cast<unsigned long long>(race_totals[1]),static_cast<unsigned long long>(race_totals[2]),static_cast<unsigned long long>(race_totals[3]),static_cast<unsigned long long>(race_totals[4]),race_batches.size());
            }
            std::set<std::uint64_t> written;std::string failed_op;
            // 複製佇列的獨立上傳通道：D3D12 的複製佇列與繪圖佇列同時執行，程式常逐批送出小量上傳並等它的 fence 才送下一批；
            // 排進共用的 Metal 佇列時，每批都要等先前提交的整幀繪圖。只含「零複製上傳緩衝 → 一般 GPU 資源」的清單改由
            // 後端的獨立佇列立即執行。遇到其他命令就離開通道：先前收集的複製照樣送出，其餘命令在共用佇列上排在它之後。
            // 進入條件：本佇列先前在共用佇列上的工作與它等待的 fence 都已由 GPU 完成。
            auto& lane_state=bridge.queue_states[self];std::vector<GraphicsUpload> lane_uploads;bool lane=false;
            if(const auto type=bridge.queues.find(self);submit_job && d3d12_upload_lane_enabled() && type!=bridge.queues.end() && type->second==3){
                std::erase_if(lane_state.lane_blocks,[](const auto& block){return block.first->value.load(std::memory_order_acquire)>=block.second;});
                lane=lane_state.lane_blocks.empty() && (lane_state.lane || !lane_state.done || lane_state.done->load(std::memory_order_acquire));
                if(!lane && lane_state.lane_used)native.graphics_upload_order();
            }
            const auto submit_lane=[&]{
                if(lane_uploads.empty())return;
                const auto uploads=std::move(lane_uploads);lane_uploads.clear();
                lane_state.done=native.graphics_upload(uploads);lane_state.lane=lane_state.lane_used=true;
            };
            const auto leave_lane=[&]{if(!lane)return;lane=false;submit_lane();if(lane_state.lane_used)native.graphics_upload_order();};
            // 目的不得有延後中的附件清除、保留磚或 CPU 後備；來源須是 GPU 可直接讀取的客體記憶體。
            const auto lane_pair=[](const D3D12State::Resource& target,const D3D12State::Resource& source){
                return source.dimension==1 && source.host_shared && source.gpu && !source.reserved && target.gpu && !target.cpu && !target.host_shared && !target.reserved && !(target.flags&3U);};
            const auto lane_take=[&](GraphicsUpload upload){
                if(!native.graphics_upload_accepts(upload)){leave_lane();return false;}
                lane_uploads.push_back(std::move(upload));return true;};
            // 根常數暫存區：每段 256 位元組對齊（與 CBV 位移相同），每段只寫一次再綁定，直接寫入共享記憶體。原本每次繪製
            // 都為每個 32 位元常數參數新建一個 Metal 緩衝（核心配置＋清零）再上傳。暫存區跟著繪製被後端保留到 GPU 完成。
            constexpr std::uint32_t constant_arena_size=64U<<10;std::shared_ptr<GraphicsResource> constant_arena;std::uint32_t constant_arena_used=constant_arena_size;
            // 根 SRV／UAV 描述元的單項表記錄（16 位元組：Metal 緩衝位址＋長度），供改走描述元表的離散緩衝使用。
            constexpr std::uint32_t record_arena_size=64U<<10;std::shared_ptr<GraphicsResource> record_arena;std::uint32_t record_arena_used=record_arena_size;
            const bool pass_active=d3d12_pass_stats_active();GraphicsView pass_target{};unsigned pass_draws=0;std::uint64_t pass_pipeline=0,pass_vs=0,pass_ps=0;
            const auto pass_dump=[&](const GraphicsView& target,const char* when){
                if(!target.resource)return;const auto& desc=target.resource->desc;
                if(desc.dimension!=3 || desc.width<960 || desc.height<540)return;
                const auto sequence=d3d12_pass_stats().sequence.fetch_add(1,std::memory_order_relaxed);
                try{
                    GraphicsView whole{target.resource};whole.level=target.level;whole.slice=target.slice;whole.slices=1;
                    const auto pixels=native.graphics_read(whole);
                    const auto w=std::max(1U,desc.width>>target.level),h=std::max(1U,desc.height>>target.level);
                    const auto bpp=pixels.size()/(std::size_t{w}*h);if(!bpp)return;
                    std::set<std::uint64_t> distinct;const auto texels=pixels.size()/bpp;
                    for(std::size_t i=0;i<texels;i+=std::max<std::size_t>(1,texels/4096)){std::uint64_t word=0;std::memcpy(&word,pixels.data()+i*bpp,std::min<std::size_t>(bpp,8));distinct.insert(word);}
                    std::uint32_t first=0;std::memcpy(&first,pixels.data(),std::min<std::size_t>(bpp,4));
                    std::fprintf(stderr,"[d3d12_pass] seq=%u %s target=%p f=%u %ux%u slice=%u draws=%u pipeline=%#llx vs=%016llx ps=%016llx distinct=%zu first=%08x\n",sequence,when,
                        static_cast<const void*>(target.resource.get()),target.format?target.format:desc.format,w,h,target.slice,pass_draws,static_cast<unsigned long long>(pass_pipeline),
                        static_cast<unsigned long long>(pass_vs),static_cast<unsigned long long>(pass_ps),distinct.size(),first);
                    const auto sw=w/4,sh=h/4;std::vector<std::uint8_t> small(std::size_t{sw}*sh*bpp);
                    for(unsigned y=0;y<sh;++y)for(unsigned x=0;x<sw;++x)std::memcpy(small.data()+(std::size_t{y}*sw+x)*bpp,pixels.data()+(std::size_t{y}*4*w+x*4)*bpp,bpp);
                    std::filesystem::create_directories(d3d12_pass_stats().dir);char name[160];
                    std::snprintf(name,sizeof name,"pass-%05u-%s-f%u-%ux%u.raw",sequence,when,target.format?target.format:desc.format,sw,sh);
                    std::ofstream out(std::filesystem::path(d3d12_pass_stats().dir)/name,std::ios::binary);out.write(reinterpret_cast<const char*>(small.data()),static_cast<std::streamsize>(small.size()));
                }catch(const std::exception& error){std::fprintf(stderr,"[d3d12_pass] seq=%u %s 讀回失敗：%s\n",sequence,when,error.what());}
            };
            // 同一診斷：X64ARM_TRACE_D3D12_PASS_SRVS=<著色器鍵,…>：命中的繪製／派送把該階段的 SRV 與前兩個常數緩衝讀回（紋理存原始檔、緩衝列前 16 個浮點數）。
            const auto pass_inputs=[&](const GraphicsStage& stage,unsigned stage_index,std::uint64_t key){
                static const char* const srv_keys=std::getenv("X64ARM_TRACE_D3D12_PASS_SRVS");if(!srv_keys || !key)return;
                char hex[17];std::snprintf(hex,sizeof hex,"%016llx",static_cast<unsigned long long>(key));
                if(std::string_view(srv_keys).find(hex)==std::string_view::npos)return;
                const auto sequence=d3d12_pass_stats().sequence.load(std::memory_order_relaxed);
                const auto floats=[](const std::vector<std::uint8_t>& data,std::size_t limit){std::string text;char cell[24];
                    for(std::size_t i=0;i+4<=data.size() && i/4<limit;i+=4){float value;std::memcpy(&value,data.data()+i,4);std::snprintf(cell,sizeof cell,"%g ",value);text+=cell;}return text;};
                const auto words=[](const std::vector<std::uint8_t>& data,std::size_t limit){std::string text;char cell[16];
                    for(std::size_t i=0;i+4<=data.size() && i/4<limit;i+=4){std::uint32_t value;std::memcpy(&value,data.data()+i,4);std::snprintf(cell,sizeof cell,"%x ",value);text+=cell;}return text;};
                for(unsigned i=0;i<2;++i)if(stage.constants[i]){
                    try{GraphicsView range{stage.constants[i]};range.first=stage.constant_offsets[i];
                        range.count=static_cast<std::uint32_t>(std::min<std::uint64_t>(4096,stage.constants[i]->desc.width-std::min<std::uint64_t>(range.first,stage.constants[i]->desc.width)));
                        const auto data=native.graphics_read(range);
                        std::fprintf(stderr,"[d3d12_pass_srv] seq=%u key=%s stage=%u cb%u %s\n",sequence,hex,stage_index,i,floats(data,256).c_str());
                        std::fprintf(stderr,"[d3d12_pass_srv] seq=%u key=%s stage=%u cb%u_hex %s\n",sequence,hex,stage_index,i,words(data,1024).c_str());
                    }catch(const std::exception& error){std::fprintf(stderr,"[d3d12_pass_srv] seq=%u stage=%u cb%u 讀回失敗：%s\n",sequence,stage_index,i,error.what());}
                }
                for(unsigned i=0;i<stage.resources.size();++i){
                    const auto& view=stage.resources[i];if(!view.resource)continue;const auto& desc=view.resource->desc;
                    try{
                        if(desc.dimension==1){
                            GraphicsView range=view;range.count=std::min<std::uint32_t>(view.count?view.count:64,64);
                            std::fprintf(stderr,"[d3d12_pass_srv] seq=%u key=%s stage=%u t%u=%p buffer width=%u first=%u count=%u %s\n",sequence,hex,stage_index,i,static_cast<const void*>(view.resource.get()),desc.width,view.first,view.count,words(native.graphics_read(range),16).c_str());
                            continue;
                        }
                        GraphicsView whole{view.resource};whole.level=view.level;whole.slice=view.slice;whole.slices=desc.dimension==4?std::max(1U,desc.depth>>view.level):1U;
                        const auto pixels=native.graphics_read(whole);std::set<std::uint32_t> distinct;const auto count=pixels.size()/4;
                        for(std::size_t k=0;k<count;k+=std::max<std::size_t>(1,count/4096)){std::uint32_t word;std::memcpy(&word,pixels.data()+k*4,4);distinct.insert(word);}
                        const auto w=std::max(1U,desc.width>>view.level),h=std::max(1U,desc.height>>view.level),depth=desc.dimension==4?std::max(1U,desc.depth>>view.level):1U;
                        std::fprintf(stderr,"[d3d12_pass_srv] seq=%u key=%s stage=%u t%u=%p dim=%u f=%u view_f=%u %ux%ux%u level=%u levels=%u view_levels=%u bytes=%zu distinct=%zu %s\n",sequence,hex,stage_index,i,static_cast<const void*>(view.resource.get()),desc.dimension,desc.format,view.format,w,h,depth,view.level,desc.levels,view.levels,pixels.size(),distinct.size(),words(pixels,8).c_str());
                        std::filesystem::create_directories(d3d12_pass_stats().dir);char name[200];
                        std::snprintf(name,sizeof name,"srv-%05u-%s-s%u-t%u-d%u-f%u-%ux%ux%u.raw",sequence,hex,stage_index,i,desc.dimension,view.format?view.format:desc.format,w,h,depth);
                        std::ofstream out(std::filesystem::path(d3d12_pass_stats().dir)/name,std::ios::binary);out.write(reinterpret_cast<const char*>(pixels.data()),static_cast<std::streamsize>(pixels.size()));
                    }catch(const std::exception& error){std::fprintf(stderr,"[d3d12_pass_srv] seq=%u stage=%u t%u 讀回失敗：%s\n",sequence,stage_index,i,error.what());}
                }
                for(unsigned i=0;i<stage.samplers.size();++i)if(stage.samplers[i])std::fprintf(stderr,"[d3d12_pass_srv] seq=%u key=%s stage=%u s%u=%p\n",sequence,hex,stage_index,i,static_cast<const void*>(stage.samplers[i].get()));
            };
            try{
                // 建立過 SRV／UAV 的保留緩衝：描述元表鏡像只在描述元改寫時重新解析，每次提交先把 UPLOAD 堆積磚整批上傳（同一呼叫內之後的
                // 使用不再重複）；只經根描述元或複製存取的保留緩衝，依實際用到的範圍上傳（gpu_resource_of）。
                // 有磚別名的保留緩衝不必上傳（檢視直接讀堆積記憶體）；對映變動或重建間隔已過時在這裡重新判定。
                for(const auto object:bridge.cpu_tiled)if(const auto tiled=bridge.resources.find(object);tiled!=bridge.resources.end()){
                    auto& r=tiled->second;
                    if(!r.reserved)continue;
                    if(r.reserved->tile_alias_stale || (r.reserved->tile_alias_pending && std::chrono::steady_clock::now()>=r.reserved->tile_alias_after))refresh_tile_alias(r,object);
                    if(!r.reserved->tile_alias && std::atomic_ref<std::uint8_t>(r.reserved->viewed).load(std::memory_order_relaxed))gpu_resource_of(r,object,0,r.width,"view");
                }
                // 追蹤中的清除：清除後到資源轉換（或這次提交結束）之前，資源只能當附件使用，後端可把清除延到第一個附加它的 pass。
                // 提交結束一律生效：D3D12 在 ExecuteCommandLists 之間會衰減並隱含提升狀態，之後的讀取不保證有 barrier。
                struct TrackedClears {
                    NativeGraphics& native;std::vector<const GraphicsResource*> resources;
                    explicit TrackedClears(NativeGraphics& target):native(target){}
                    TrackedClears(const TrackedClears&)=delete;TrackedClears& operator=(const TrackedClears&)=delete;
                    void add(const GraphicsResource* resource){if(std::find(resources.begin(),resources.end(),resource)==resources.end())resources.push_back(resource);}
                    void settle(){if(resources.empty())return;resources.clear();native.graphics_clear_barrier({});}
                    void settle(const std::shared_ptr<GraphicsResource>& resource){
                        if(std::erase(resources,resource.get()))native.graphics_clear_barrier(resource);}
                    ~TrackedClears(){try{settle();}catch(...){}}
                } tracked_clears(native);
                // DiscardResource（或帶 DISCARD 的貼圖 barrier）後內容未定義：在同一次提交內、資源再有其他用途之前，第一筆附加它的繪製
                // 不必把舊內容載回圖塊記憶體。只處理單一子資源的貼圖；任何點名它的 barrier 與清除都會取消。
                std::vector<const GraphicsResource*> discarded;
                static const bool discard_loads=[] {const auto* text=std::getenv("X64ARM_D3D12_DISCARD_LOADS");return !text || std::string_view(text)!="0";}();
                native.graphics_order_encoders();
                for(const auto& program:programs){
                    // 提交執行緒在命令清單之間讓出圖形鎖給等待者（協調者本地的 D3D12 方法、Map 等），每次最多讓 0.2 ms：
                    // 一次提交常含多條清單、重播數毫秒，連續持鎖會讓協調者與其他 worker 一起等。清單之間不保留重播快取。
                    if(submit_job && program!=programs.front() && graphics_waiters().load(std::memory_order_relaxed) && graphics_guard.owns_lock()){
                        graphics_guard.unlock();
                        const auto until=std::chrono::steady_clock::now()+std::chrono::microseconds(200);
                        while(graphics_waiters().load(std::memory_order_relaxed) && std::chrono::steady_clock::now()<until)host_yield();
                        lock_graphics(graphics_guard);
                    }
                    // 重播狀態：運算與繪圖各自的根簽章與根參數（D3D12 兩者獨立），以及管線、IA／RS／OM 狀態。
                    // 根參數依索引存放：D3D12 根簽章最多 64 個 DWORD，參數數不超過 64；超出的索引在設定時略過（原本每次綁定都查 std::map）。
                    // versions：每個根參數最近一次改變值時的序號（changes 遞增），供未變動的參數沿用上一次綁定結果。
                    struct Roots {
                        std::uint64_t root{};std::array<std::uint64_t,64> tables{},views{};std::array<std::vector<std::uint8_t>,64> constants;
                        std::array<std::uint64_t,64> versions{};std::uint64_t changes{1};
                        void table(std::uint32_t index,std::uint64_t value){if(index<tables.size() && tables[index]!=value){tables[index]=value;versions[index]=++changes;}}
                        void view(std::uint32_t index,std::uint64_t value){if(index<views.size() && views[index]!=value){views[index]=value;versions[index]=++changes;}}
                        void constant(std::uint32_t index,std::uint32_t offset,std::span<const std::uint8_t> data){
                            if(index>=constants.size() || data.empty())return;
                            auto& target=constants[index];if(target.size()>=offset+data.size() && !std::memcmp(target.data()+offset,data.data(),data.size()))return;
                            if(target.size()<offset+data.size())target.resize(offset+data.size());
                            std::memcpy(target.data()+offset,data.data(),data.size());versions[index]=++changes;
                        }
                    };
                    struct StreamBinding {std::uint64_t address{},size{},counter{};};
                    std::array<StreamBinding,4> stream_bindings{};
                    Roots compute_roots,graphics_roots;std::uint64_t pipeline=0;GraphicsDraw draw;std::uint32_t target_count=0;
                    // SetDescriptorHeaps 設定的 CBV_SRV_UAV 與取樣器堆積：直接索引堆積（SM6.6）的著色器綁定其鏡像。
                    std::array<D3D12State::Heap*,2> bound_heaps{};
                    draw.explicit_uav_order=true; // D3D12 語義：draw 間 UAV 順序只由 UAV barrier 指定。
                    // 繪製直接重用重播狀態 draw（不再每次整份複製約 62 KB 的 GraphicsDraw 再解構）：VS／PS stage 只清除上次寫入的槽位，
                    // 管線決定的 layout／blend 等只在管線切換時更新（draw_pipeline），每次繪製的參數於繪製前重設。
                    struct StageExtent {std::size_t constants{},resources{},unordered{},samplers{};};
                    std::array<StageExtent,6> draw_extents;std::uint64_t draw_pipeline=0;
                    // 各階段上一次綁定：計畫相同、bind_epoch 未變時，只重做 version 之後改變過的根參數。bind_epoch 在可能改變資源、描述元堆積
                    // 或上傳狀態的命令（複製、dispatch、barrier、換堆積、讓出圖形鎖等）後遞增；只設定根參數、IA／RS／OM 的命令與繪製不影響。
                    struct StageBinding {std::shared_ptr<const D3D12BindPlan> plan;std::uint64_t epoch{},version{};};
                    std::array<StageBinding,6> draw_bindings;std::uint64_t bind_epoch=1;
                    const auto clear_stage=[](GraphicsStage& stage,StageExtent& extent){
                        stage.shader.reset();stage.tables.clear();
                        for(std::size_t i=0;i<extent.constants;++i){stage.constants[i].reset();stage.constant_offsets[i]=0;}
                        for(std::size_t i=0;i<extent.resources;++i)stage.resources.clear(i);std::fill_n(stage.unordered.begin(),extent.unordered,GraphicsView{});
                        for(std::size_t i=0;i<extent.samplers;++i)stage.samplers[i].reset();
                        extent={};
                    };
                    std::uint64_t occlusion_heap=0;std::uint32_t occlusion_index=0;
                    // 共用緩衝 16384 格（128 KiB，在 Metal 可見度緩衝上限內）；每個查詢開始時至少保留 occlusion_slots 格。
                    constexpr std::uint32_t occlusion_slots=4096,occlusion_arena_slots=16384;
                    // 重播期間資源表與位址索引不增刪：每個描述元表項目的資源查找改用小型直接對應快取（原本是千筆級 std::map 的
                    // 樹狀查找、以快取未命中為主）；GPU 位址另記最近解析的資源範圍（常數緩衝多來自少數環狀緩衝）。
                    std::array<std::pair<std::uint64_t,D3D12State::Resource*>,1024> resource_slots{};
                    const auto resource_of=[&](std::uint64_t object)->D3D12State::Resource*{
                        auto& slot=resource_slots[((object>>4)^(object>>14))&1023U];
                        if(slot.second && slot.first==object)return slot.second;
                        const auto found=bridge.resources.find(object);if(found==bridge.resources.end())return nullptr;
                        slot={object,&found->second};return slot.second;
                    };
                    struct RecentRange {std::uint64_t begin{},end{},object{};};std::array<RecentRange,8> recent_ranges{};unsigned recent_next=0;
                    const auto replay_resource_at=[&](std::uint64_t address)->std::pair<std::uint64_t,std::uint64_t>{
                        for(const auto& hit:recent_ranges)if(hit.object && address>=hit.begin && address<hit.end)return {hit.object,address-hit.begin};
                        const auto [object,offset]=resource_at(address);
                        if(object)if(const auto* r=resource_of(object))recent_ranges[recent_next++%recent_ranges.size()]={r->address,r->address+std::max<std::uint64_t>(r->width,1),object};
                        return {object,offset};
                    };
                    // CBV 位址依 D3D12 規範 256 位元組對齊：綁定上層緩衝並設定位移，只上傳用到的範圍，不再為子範圍另建緩衝。
                    const auto constant_view=[&](std::uint64_t address,std::uint32_t size)->std::pair<std::shared_ptr<GraphicsResource>,std::uint32_t>{
                        const auto [object,offset]=replay_resource_at(address);if(!object || offset>UINT32_MAX)return {};auto* resource=resource_of(object);
                        if(!resource)throw std::out_of_range("CBV 資源不存在");if(!resource->cpu && !resource->gpu)return {};
                        auto view=gpu_resource_of(*resource,object,offset,size?size:UINT64_MAX,"cbv");
                        // 診斷：傾印那一幀列出每次 CBV 解析的客體位址、內容雜湊（最多 256 位元組）與前 16 個浮點數（緊接在使用它的繪製之前）。
                        if(pass_active){
                            const auto guest_at=resource->cpu_address(offset);
                            const auto length=static_cast<std::uint32_t>(std::min<std::uint64_t>({std::uint64_t{size?size:256U},256,65536-offset%65536}));
                            std::string floats;std::uint64_t content_hash=0;
                            if(guest_at)try{
                                const auto content=bytes(guest_at,length);content_hash=UINT64_C(1469598103934665603);for(const auto byte:content)content_hash=(content_hash^byte)*UINT64_C(1099511628211);
                                char cell[24];for(std::size_t i=0;i+4<=content.size() && i<64;i+=4){float value;std::memcpy(&value,content.data()+i,4);std::snprintf(cell,sizeof cell,"%.5g ",static_cast<double>(value));floats+=cell;}
                            }catch(const std::exception&){floats="讀取失敗";}
                            std::fprintf(stderr,"[d3d12_pass_cbv] seq=%u 資源=%llx 位移=%llu 大小=%u 客體=%llx 後端=%p 雜湊=%016llx 浮點=%s\n",d3d12_pass_stats().sequence.load(std::memory_order_relaxed),static_cast<unsigned long long>(object),
                                static_cast<unsigned long long>(offset),size,static_cast<unsigned long long>(guest_at),static_cast<const void*>(view.get()),static_cast<unsigned long long>(content_hash),floats.c_str());
                        }
                        if(upload_race && race_samples.size()<8192){
                            // 客體位址：一般上傳緩衝是 cpu＋位移；保留緩衝查該磚對映到的 UPLOAD 堆積位址。
                            const auto guest_address=resource->cpu_address(offset);
                            const auto length=static_cast<std::uint32_t>(std::min<std::uint64_t>({std::uint64_t{size?size:256U},256,65536-offset%65536}));
                            if(guest_address)if(const auto hash=race_hash(guest_address,length))race_samples.push_back({guest_address,length,*hash});
                        }
                        // 診斷（X64ARM_TRACE_D3D12_CBV_HEAP=<最小>-<最大>）：寬度落在範圍內的 CBV 資源各列一次堆積類型與後端資源，追查常數由 CPU 或 GPU 寫入。
                        if(static const char* const range=std::getenv("X64ARM_TRACE_D3D12_CBV_HEAP");range){
                            static const auto bounds=[]{const char* text=std::getenv("X64ARM_TRACE_D3D12_CBV_HEAP");char* end=nullptr;const auto low=std::strtoull(text,&end,10);return std::pair{low,*end=='-'?std::strtoull(end+1,nullptr,10):low};}();
                            thread_local std::set<std::uint64_t> logged;
                            if(resource->width>=bounds.first && resource->width<=bounds.second && logged.insert(object).second)
                                std::fprintf(stderr,"d3d12_cbv 物件=%llx 寬=%llu 位移=%llu heap=%u cpu=%d host_shared=%d 後端=%p\n",static_cast<unsigned long long>(object),static_cast<unsigned long long>(resource->width),
                                    static_cast<unsigned long long>(offset),resource->heap_type,resource->cpu?1:0,resource->host_shared?1:0,static_cast<const void*>(view.get()));
                        }
                        return {std::move(view),static_cast<std::uint32_t>(offset)};
                    };
                    // 鏡像中的 CBV 可指向已釋放或未對應的位址（GPU 未存取即合法）：視為空項目，不中止整批重播。
                    const auto mirror_constant=[&](std::uint64_t address,std::uint32_t size,GraphicsView& view){
                        if(!address)return;
                        try{auto [resource,offset]=constant_view(address,size);if(!resource)return;view.resource=std::move(resource);view.first=offset;view.count=size;}
                        catch(const std::out_of_range&){view={};}
                    };
                    // 描述元表鏡像：把待更新的描述元換成後端的資源 ID／緩衝位址，寫入 GPU 鏡像。
                    const auto refresh_mirror=[&](D3D12State::Heap& heap){
                        if(heap.dirty.empty() || (!std::atomic_ref<bool>(heap.any_dirty).load(std::memory_order_seq_cst) && heap.mirrors[0]))return;
                        std::atomic_ref<bool>(heap.any_dirty).store(false,std::memory_order_seq_cst);
                        struct MirrorTime {D3D12Submitter* submitter;std::uint64_t from,items{};
                            ~MirrorTime(){if(submitter){submitter->stats.mirror.fetch_add(D3D12Submitter::now_ns()-from,std::memory_order_relaxed);
                                submitter->stats.mirror_calls.fetch_add(1,std::memory_order_relaxed);submitter->stats.mirror_items.fetch_add(items,std::memory_order_relaxed);}}
                        } mirror_time{D3D12Submitter::tracing()?d3d12_submitter_.get():nullptr,0};if(mirror_time.submitter)mirror_time.from=D3D12Submitter::now_ns();
                        const unsigned mirror_count=heap.counter_mirror?3U:2U;unsigned fresh=0;
                        for(unsigned m=0;m<mirror_count;++m)if(!heap.mirrors[m]){
                            GraphicsResourceDesc d;d.dimension=1;d.width=heap.count*(m?16U:8U);d.bind=0x8c;heap.mirrors[m]=native.graphics_resource(d);fresh|=1U<<m;}
                        if(heap.typed_mirror && !heap.mirrors[3]){
                            GraphicsResourceDesc d;d.dimension=1;d.width=heap.count*16U;d.bind=0x8c;heap.mirrors[3]=native.graphics_resource(d);fresh|=8U;}
                        const bool sparse=device.pool && heap.type==0;
                        if(sparse && fresh){
                            if(heap.mirrored.empty())heap.mirrored.assign((heap.count+63U)/64U,0);
                            native.graphics_post([fresh,mirrors=heap.mirrors,direct=heap.direct](NativeGraphics& backend){
                                std::array<std::uint64_t,2> empty{};std::shared_ptr<void> keep;backend.graphics_descriptor(GraphicsView{},6,empty,keep);
                                std::vector<std::uint64_t> pattern(8192);
                                for(unsigned m=0;m<mirrors.size();++m)if(fresh&(1U<<m)){
                                    const auto value=m==0 || m==3?empty[0]:0U;for(std::size_t i=0;i<pattern.size();++i)pattern[i]=m==0 || !(i&1U)?value:0U;
                                    const auto bytes=std::span(reinterpret_cast<const std::uint8_t*>(pattern.data()),pattern.size()*8);const auto width=mirrors[m]->desc.width;
                                    for(std::uint32_t at=0;at<width;){const auto size=std::min<std::uint32_t>(width-at,static_cast<std::uint32_t>(bytes.size()));
                                        GraphicsView view{mirrors[m]};view.first=at;view.count=size;backend.graphics_write_unused(view,bytes.first(size));at+=size;}
                                    if(!direct || m==2)continue;
                                    if(m==0)direct->empty.store(empty[0],std::memory_order_release);
                                    (m==0?direct->textures:m==1?direct->buffers:direct->typed).store(backend.graphics_shared_bytes(mirrors[m]),std::memory_order_release);
                                }
                            });
                        }
                        // UAV 計數器鏡像項目：計數器緩衝＋位移（與 attach_counter 相同的解析），長度 4。
                        const auto counter_view=[&](const Descriptor& entry){
                            GraphicsView view;if(!heap.counter_mirror || entry.type!=D3D12State::Descriptor::Type::Unordered || !entry.data || !entry.data->counter)return view;
                            auto* const counter=resource_of(entry.data->counter);if(!counter || entry.data->counter_offset+4>counter->width)return view;
                            view.resource=gpu_resource_of(*counter,entry.data->counter,entry.data->counter_offset,4,"counter");view.first=static_cast<std::uint32_t>(entry.data->counter_offset);view.count=4;return view;
                        };
                        const auto put=[](std::vector<std::uint8_t>& out,std::size_t at,std::uint64_t value){for(unsigned b=0;b<8;++b)out[at+b]=static_cast<std::uint8_t>(value>>(8*b));};
                        // 依命令順序改寫的項目：引擎換過底層緩衝者，以及先前的依序改寫尚未在 GPU 完成者（見 Heap::ordered）。
                        std::vector<std::uint32_t> ordered;
                        if(!heap.ordered.empty() || !heap.ordered_inflight.empty()){
                            std::vector<std::uint32_t> settled;
                            std::erase_if(heap.ordered_inflight,[&](const auto& entry){if(!entry.second->load(std::memory_order_acquire))return false;settled.push_back(entry.first);return true;});
                            ordered.swap(heap.ordered);for(const auto& entry:heap.ordered_inflight)ordered.push_back(entry.first);
                            std::sort(ordered.begin(),ordered.end());ordered.erase(std::unique(ordered.begin(),ordered.end()),ordered.end());
                            for(const auto index:settled)if(!std::binary_search(ordered.begin(),ordered.end(),index))
                                std::atomic_ref<std::uint8_t>(heap.dirty[index]).fetch_and(static_cast<std::uint8_t>(~D3D12State::SlotStates::ordered),std::memory_order_seq_cst);
                        }
                        const auto in_order=[&](std::uint32_t index){return !ordered.empty() && std::binary_search(ordered.begin(),ordered.end(),index);};
                        const auto note_ordered=[&](const std::vector<std::uint32_t>& written){
                            if(written.empty())return;d3d12_tile_event("描述元依序改寫",written.size());const auto done=native.graphics_fence_pending();
                            for(const auto index:written)heap.ordered_inflight.emplace_back(index,done);};
                        // 記下每個鏡像項目目前指向哪個以堆積分頁承載的保留緩衝（0＝都不是），換緩衝時據此重新解析。
                        const auto tag_mirror=[&](std::uint32_t index,D3D12State::Resource* resource){
                            const auto tag=resource && resource->reserved && resource->reserved->host_pages?resource->reserved->tag:0U;
                            if(heap.mirror_tags.empty()){if(!tag)return;heap.mirror_tags.assign(heap.count,0);}
                            heap.mirror_tags[index]=tag;if(tag){resource->reserved->mirrored=true;heap.mirror_tag_end=std::max(heap.mirror_tag_end,index+1);}
                        };
                        const auto constant_owner=[&](std::uint64_t address,const GraphicsView& view)->D3D12State::Resource*{
                            if(!view.resource || !view.resource->host_tiles)return nullptr;
                            const auto [owner,offset]=replay_resource_at(address);return owner?resource_of(owner):nullptr;};
                        thread_local std::vector<std::uint32_t> pending;pending.clear();
                        // 先取摘要再取區塊：寫入方依區塊→摘要→any_dirty 設定，這次漏掉的位元必定留在摘要與 any_dirty，下次再處理。
                        for(std::size_t group=0;group<heap.dirty_summary.size();++group){
                            if(!std::atomic_ref<std::uint64_t>(heap.dirty_summary[group]).load(std::memory_order_relaxed))continue;
                            for(auto chunks=std::atomic_ref<std::uint64_t>(heap.dirty_summary[group]).exchange(0,std::memory_order_seq_cst);chunks;chunks&=chunks-1){
                                const auto chunk=group*64+static_cast<std::size_t>(std::countr_zero(chunks));
                                for(auto bits=std::atomic_ref<std::uint64_t>(heap.dirty_chunks[chunk]).exchange(0,std::memory_order_seq_cst);bits;bits&=bits-1){
                                    const auto i=static_cast<std::uint32_t>(chunk*64+static_cast<std::size_t>(std::countr_zero(bits)));
                                    // 清除待更新標記與登記在途更新是同一次原子操作，直寫端不會看到兩者之間的空檔。
                                    using States=D3D12State::SlotStates;std::atomic_ref<std::uint8_t> state(heap.dirty[i]);
                                    for(auto value=state.load(std::memory_order_seq_cst);value&States::pending;){
                                        if(sparse && value>=States::crowded){native.graphics_sync();value=state.load(std::memory_order_seq_cst);if(value>=States::crowded)throw std::logic_error("描述元鏡像的在途更新數沒有歸還");}
                                        const auto next=static_cast<std::uint8_t>((value&~States::pending)+(sparse?States::posted:0));
                                        if(state.compare_exchange_weak(value,next,std::memory_order_seq_cst)){pending.push_back(i);break;}
                                    }
                                }
                            }
                        }
                        mirror_time.items=pending.size();
                        if(device.pool){
                            // 前端只解析資源（需要 bridge 表格），描述元值計算與鏡像寫入依序交給編碼執行緒。
                            // kind：0＝SRV／UAV、1＝CBV（緩衝鏡像放位址＋大小）、2＝取樣器（取樣器堆積的鏡像 0）。
                            struct Update {std::uint32_t index;bool uav;GraphicsView view;std::shared_ptr<D3D12State::MirrorCache> cache;std::uint8_t kind{};std::shared_ptr<GraphicsSampler> sampler;GraphicsView counter{};std::uint64_t seq{};bool ordered{};std::shared_ptr<const std::atomic<bool>> alive{};};
                            auto updates=std::make_shared<std::vector<Update>>();if(!sparse)updates->reserve(pending.size());
                            for(const auto i:pending){
                                const auto entry=d3d12_read_descriptor(bridge,heap,i);
                                if(mirror_time.submitter){
                                    unsigned kind=entry.type==D3D12State::Descriptor::Type::Constant?0U:1U;
                                    if(entry.resource && entry.data){const auto* const owner=resource_of(entry.resource);
                                        kind=entry.data->mirror && entry.data->mirror->published.load(std::memory_order_relaxed)?4U:owner && owner->stable_view()?2U:3U;}
                                    mirror_time.submitter->stats.mirror_kinds[kind].fetch_add(1,std::memory_order_relaxed);
                                }
                                if(sparse){
                                    // 沒開 CBV 鏡像時，CBV 的鏡像值與空描述元相同。
                                    const bool blank=entry.type==D3D12State::Descriptor::Type::Empty || (entry.type==D3D12State::Descriptor::Type::Constant && !heap.constant_mirror);
                                    std::atomic_ref word(heap.mirrored[i>>6]);const auto bit=std::uint64_t{1}<<(i&63U);
                                    if(blank && !(word.load(std::memory_order_relaxed)&bit) && !in_order(i)){
                                        std::atomic_ref<std::uint8_t>(heap.dirty[i]).fetch_sub(D3D12State::SlotStates::posted,std::memory_order_release);continue;}
                                    if(blank)word.fetch_and(~bit,std::memory_order_relaxed);else word.fetch_or(bit,std::memory_order_relaxed);
                                }
                                if(heap.type==1){updates->push_back({i,false,{},{},2,entry.type==D3D12State::Descriptor::Type::Sampler?entry.sampler():nullptr});continue;}
                                if(entry.type==D3D12State::Descriptor::Type::Constant){
                                    GraphicsView view;if(heap.constant_mirror)mirror_constant(entry.address,entry.size,view);
                                    tag_mirror(i,constant_owner(entry.address,view));
                                    updates->push_back({i,false,std::move(view),{},1,{}});continue;
                                }
                                const bool uav=entry.type==D3D12State::Descriptor::Type::Unordered;GraphicsView view;
                                auto* const live=entry.resource?resource_of(entry.resource):nullptr;tag_mirror(i,live);
                                if((entry.type==D3D12State::Descriptor::Type::Shader || uav) && live){
                                    auto& resource=*live;view=entry.view();view.resource=resource.dimension==1?gpu_resource_of(resource,entry.resource,view.first,view.count?view.count:UINT64_MAX,"mirror"):resource.gpu;}
                                // 診斷（X64ARM_TRACE_D3D12_MIRROR_NULL=1）：SRV／UAV 描述元解析不出 GPU 資源（鏡像會是空項目）的原因，每個資源只印一次。
                                if(static const bool trace_null=std::getenv("X64ARM_TRACE_D3D12_MIRROR_NULL")!=nullptr;trace_null &&
                                   (entry.type==D3D12State::Descriptor::Type::Shader || uav) && !view.resource){
                                    static std::mutex seen_lock;static std::set<std::uint64_t> seen;const std::lock_guard seen_guard(seen_lock);
                                    if(seen.size()<256 && seen.insert(entry.resource).second)
                                        std::fprintf(stderr,"[d3d12_mirror_null] heap_index=%u resource=%llx live=%d dimension=%u width=%llu heap_type=%u gpu=%p first=%u count=%u\n",i,
                                            static_cast<unsigned long long>(entry.resource),live?1:0,live?live->dimension:0U,static_cast<unsigned long long>(live?live->width:0),
                                            live?live->heap_type:0U,live?static_cast<void*>(live->gpu.get()):nullptr,entry.view().first,entry.view().count);
                                }
                                static std::atomic<std::uint64_t> update_seq{0};const auto seq=update_seq.fetch_add(1,std::memory_order_relaxed)+1;
                                if(d3d12_mirror_history_enabled()){d3d12_mirror_history(&heap,heap.count)[i]=static_cast<std::uint8_t>(
                                    (view.resource?0x10U:0U)|(static_cast<unsigned>(entry.type)&7U)|0x80U);d3d12_mirror_written(&heap,heap.count)[i]=seq;}
                                updates->push_back({i,uav,std::move(view),entry.mirror(),0,{},counter_view(entry),seq});
                                if(heap.direct && live && updates->back().cache && updates->back().view.resource && live->stable_view())updates->back().alive=live->life.share();
                            }
                            std::vector<std::uint32_t> written_ordered;
                            if(!ordered.empty())for(auto& update:*updates)if(in_order(update.index)){update.ordered=true;written_ordered.push_back(update.index);
                                std::atomic_ref<std::uint8_t>(heap.dirty[update.index]).fetch_or(D3D12State::SlotStates::ordered,std::memory_order_seq_cst);}
                            if(!heap.posted_keep)heap.posted_keep=std::make_shared<D3D12State::ZeroPageArray<std::shared_ptr<void>>>(heap.count);
                            if(updates->empty())return;
                            native.graphics_post([updates,keeps=heap.posted_keep,textures=heap.mirrors[0],buffers=heap.mirrors[1],counters=heap.counter_mirror?heap.mirrors[2]:nullptr,typed=heap.typed_mirror?heap.mirrors[3]:nullptr,states=sparse?heap.dirty:D3D12State::SlotStates{}](NativeGraphics& backend){
                                static const bool use_cache=[] {const auto* text=std::getenv("X64ARM_D3D12_MIRROR_CACHE");return !text || std::string_view(text)!="0";}();
                                // 連續索引的描述元合併成一次鏡像寫入（每次寫入都要查資源與 Metal 緩衝位址）；順序與內容不變。
                                // 電馭判客 Benchmark +4.3%；X64ARM_D3D12_MIRROR_RUNS=0 恢復逐項寫入，對照用。
                                static const bool use_runs=[] {const auto* text=std::getenv("X64ARM_D3D12_MIRROR_RUNS");return !text || std::string_view(text)!="0";}();
                                D3D12TileTimer timer("重播端：描述元鏡像寫入");if(d3d12_memory_trace_enabled())for(const auto& update:*updates)timer.items+=update.ordered;
                                if(!timer.items)timer.key="重播端：描述元鏡像寫入（無依序）";
                                static thread_local std::vector<std::uint64_t> run_textures,run_buffers;std::uint32_t run_begin=0;
                                // 依命令順序改寫的項目先收集，整批一次送出（索引共用）；其餘 GPU 尚未引用，直接寫入。
                                std::vector<std::uint32_t> scatter_index;std::array<std::vector<std::uint8_t>,4> scatter_data;
                                const auto scatter=[&](std::size_t mirror,const void* data,std::size_t size){
                                    const auto* const from=static_cast<const std::uint8_t*>(data);scatter_data[mirror].insert(scatter_data[mirror].end(),from,from+size);};
                                const auto flush_run=[&]{
                                    if(run_textures.empty())return;
                                    GraphicsView at{textures};at.first=run_begin*8U;at.count=static_cast<std::uint32_t>(run_textures.size()*8);
                                    backend.graphics_write_unused(at,std::span(reinterpret_cast<const std::uint8_t*>(run_textures.data()),run_textures.size()*8));
                                    at=GraphicsView{buffers};at.first=run_begin*16U;at.count=static_cast<std::uint32_t>(run_buffers.size()*8);
                                    backend.graphics_write_unused(at,std::span(reinterpret_cast<const std::uint8_t*>(run_buffers.data()),run_buffers.size()*8));
                                    run_textures.clear();run_buffers.clear();
                                };
                                std::exception_ptr failure;
                                for(auto& update:*updates){
                                    std::array<std::uint64_t,2> texture{},buffer{};std::shared_ptr<void> keep,unused;
                                    auto* const cache=use_cache && update.view.resource && !update.kind?update.cache.get():nullptr;
                                    // 單一描述元無法轉成後端項目（例如後端不支援的 view 形狀）時只讓這一項成為空描述元：例外若直接離開，
                                    // 同一批後面的描述元都不會寫進鏡像，而且它們的待更新標記已被取走，之後也不會補寫（FINAL FANTASY VII REBIRTH
                                    // 的 compute 因此讀到整批沒更新的表項）。第一個例外在整批寫完後照原本的管道回報。
                                    try{
                                    if(update.kind==2){if(!backend.graphics_sampler_descriptor(update.sampler,texture[0],keep))texture[0]=0;buffer[0]=update.sampler?backend.graphics_sampler_flags(update.sampler):0U;}
                                    else if(update.kind==1){backend.graphics_descriptor(GraphicsView{},6,texture,keep);if(!update.view.resource || !backend.graphics_descriptor(update.view,8,buffer,unused))buffer={};}
                                    else if(cache && cache->valid && cache->resource==update.view.resource->serial && cache->uav==update.uav){texture[0]=cache->texture;texture[1]=cache->texture_meta;buffer=cache->buffer;keep=cache->keep;}
                                    else{
                                        if(!backend.graphics_descriptor(update.view,update.uav?7U:6U,texture,keep))backend.graphics_descriptor(GraphicsView{},6,texture,keep);
                                        if(!backend.graphics_descriptor(update.view,update.uav?9U:8U,buffer,unused)){
                                            buffer={};
                                            if(static const bool trace_null=std::getenv("X64ARM_TRACE_D3D12_MIRROR_NULL")!=nullptr;trace_null && update.view.resource && update.view.resource->desc.dimension==1)
                                                std::fprintf(stderr,"[d3d12_mirror_null] 後端拒絕緩衝描述元 index=%u width=%u first=%u count=%u\n",update.index,update.view.resource->desc.width,update.view.first,update.view.count);
                                        }
                                        if(cache && !cache->published.load(std::memory_order_relaxed)){cache->resource=update.view.resource->serial;cache->uav=update.uav;cache->texture=texture[0];cache->texture_meta=texture[1];cache->buffer=buffer;cache->keep=keep;cache->valid=true;}
                                    }
                                    if(cache && update.alive && cache->valid && !cache->published.load(std::memory_order_relaxed) && cache->resource==update.view.resource->serial){
                                        cache->alive=update.alive;cache->published.store(true,std::memory_order_release);}
                                    }catch(const std::exception& error){
                                        if(!failure)failure=std::current_exception();
                                        if(static const bool trace_errors=std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS")!=nullptr || d3d12_mirror_history_enabled();trace_errors){
                                            static std::atomic<unsigned> printed{0};
                                            if(printed.fetch_add(1,std::memory_order_relaxed)<8)
                                                std::fprintf(stderr,"[d3d12] 描述元鏡像項目失敗 index=%u kind=%u uav=%d dim=%u width=%u first=%u count=%u stride=%u flags=%u format=%u：%s\n",update.index,update.kind,update.uav?1:0,
                                                    update.view.resource?update.view.resource->desc.dimension:0U,update.view.resource?update.view.resource->desc.width:0U,update.view.first,update.view.count,
                                                    update.view.stride,update.view.flags,update.view.format,error.what());
                                        }
                                        texture={};buffer={};keep.reset();
                                        try{backend.graphics_descriptor(GraphicsView{},6,texture,keep);}catch(const std::exception&){texture={};}
                                    }
                                    const std::uint64_t buffer_entry[2]{buffer[0],buffer[1]&UINT32_MAX};
                                    if(d3d12_mirror_history_enabled() && !update.kind && !buffer[0] && update.view.stride){
                                        static std::atomic<unsigned> printed{0};
                                        if(printed.fetch_add(1,std::memory_order_relaxed)<12){
                                            std::array<std::uint64_t,2> again{};std::shared_ptr<void> again_keep;
                                            const bool recomputed=backend.graphics_descriptor(update.view,update.uav?9U:8U,again,again_keep);
                                            const GraphicsResourceDesc empty_desc{};const auto& rd=update.view.resource?update.view.resource->desc:empty_desc;
                                            std::fprintf(stderr,"[d3d12_mirror_zero] index=%u resource=%p dim=%u width=%u bind=%#x misc=%#x first=%u count=%u stride=%u flags=%u uav=%d cache=%d valid=%d 重算=%d:%llx/%llu\n",update.index,
                                                static_cast<void*>(update.view.resource.get()),rd.dimension,rd.width,rd.bind,
                                                rd.misc,update.view.first,update.view.count,update.view.stride,update.view.flags,update.uav?1:0,cache?1:0,cache && cache->valid?1:0,
                                                recomputed?1:0,static_cast<unsigned long long>(again[0]),static_cast<unsigned long long>(again[1]));
                                        }
                                    }
                                    // 診斷：記下這個槽位實際寫入的緩衝項（位址，最高位元表示寫過、次高位元表示 kind!=0）。
                                    if(d3d12_mirror_history_enabled()){d3d12_mirror_written(buffers.get(),buffers->desc.width/16)[update.index]=
                                        (buffer[0]&~(UINT64_C(3)<<62))|(UINT64_C(1)<<63)|(update.kind?UINT64_C(1)<<62:0);
                                        d3d12_mirror_written(textures.get(),buffers->desc.width/16)[update.index]=(update.seq<<16)|(std::uint64_t{update.view.stride&0xffU}<<8)|(update.view.resource?1U:0U)|(std::uint64_t{update.kind}<<4);}
                                    if(static const bool trace_null=std::getenv("X64ARM_TRACE_D3D12_MIRROR_NULL")!=nullptr;trace_null && !update.kind && !buffer[0] && update.view.resource && update.view.resource->desc.dimension==1){
                                        static std::atomic<unsigned> printed{0};
                                        if(printed.fetch_add(1,std::memory_order_relaxed)<40)
                                            std::fprintf(stderr,"[d3d12_mirror_null] 緩衝項為空 index=%u resource=%p dim=%u width=%u stride=%u first=%u count=%u flags=%u cache=%d cache_valid=%d\n",update.index,
                                                static_cast<void*>(update.view.resource.get()),update.view.resource?update.view.resource->desc.dimension:0U,update.view.resource?update.view.resource->desc.width:0U,
                                                update.view.stride,update.view.first,update.view.count,update.view.flags,cache?1:0,cache && cache->valid?1:0);
                                    }
                                    if(typed){
                                        // 型別化緩衝表：資源 ID＋後端回報的殘餘元素位移（低 32 位元）與元素數（高 32 位元）；非緩衝項目的後半為 0。
                                        const std::uint64_t typed_entry[2]{texture[0],update.kind?0:texture[1]};GraphicsView at{typed};at.first=update.index*16U;at.count=16;
                                        if(update.ordered)scatter(3,typed_entry,16);else backend.graphics_write_unused(at,std::span(reinterpret_cast<const std::uint8_t*>(typed_entry),16));
                                    }
                                    if(counters){
                                        // 計數器鏡像：只有使用計數器的堆積才建立；逐項寫入（計數器很少，不併入連續區段）。
                                        std::array<std::uint64_t,2> counter{};std::shared_ptr<void> counter_keep;
                                        if(!update.counter.resource || !backend.graphics_descriptor(update.counter,9,counter,counter_keep))counter={};
                                        const std::uint64_t counter_entry[2]{counter[0],counter[1]&UINT32_MAX};GraphicsView at{counters};at.first=update.index*16U;at.count=16;
                                        if(update.ordered)scatter(2,counter_entry,16);else backend.graphics_write_unused(at,std::span(reinterpret_cast<const std::uint8_t*>(counter_entry),16));
                                    }
                                    if(update.ordered){scatter_index.push_back(update.index);scatter(0,&texture[0],8);scatter(1,buffer_entry,16);(*keeps)[update.index]=std::move(keep);continue;}
                                    if(use_runs){
                                        if(!run_textures.empty() && update.index!=run_begin+run_textures.size())flush_run();
                                        if(run_textures.empty())run_begin=update.index;
                                        run_textures.push_back(texture[0]);run_buffers.insert(run_buffers.end(),std::begin(buffer_entry),std::end(buffer_entry));
                                        (*keeps)[update.index]=std::move(keep);continue;
                                    }
                                    GraphicsView at{textures};at.first=update.index*8U;at.count=8;
                                    backend.graphics_write_unused(at,std::span(reinterpret_cast<const std::uint8_t*>(&texture[0]),8));
                                    at=GraphicsView{buffers};at.first=update.index*16U;at.count=16;
                                    backend.graphics_write_unused(at,std::span(reinterpret_cast<const std::uint8_t*>(buffer_entry),16));
                                    (*keeps)[update.index]=std::move(keep);
                                }
                                flush_run();
                                if(!scatter_index.empty()){
                                    std::vector<GraphicsScatter> targets{{textures,scatter_data[0],8},{buffers,scatter_data[1],16}};
                                    if(counters)targets.push_back({counters,scatter_data[2],16});if(typed)targets.push_back({typed,scatter_data[3],16});
                                    backend.graphics_write_scattered(scatter_index,targets);
                                }
                                // 全部寫入鏡像之後才歸還在途數：直寫端以此確認較舊的更新都已落地。
                                if(!states.empty())for(const auto& update:*updates)std::atomic_ref<std::uint8_t>(states[update.index]).fetch_sub(D3D12State::SlotStates::posted,std::memory_order_release);
                                if(failure)std::rethrow_exception(failure);
                            });
                            note_ordered(written_ordered);
                            return;
                        }
                        if(heap.keep.size()<heap.count)heap.keep.resize(heap.count);
                        for(unsigned m=0;m<heap.mirrors.size();++m)if(heap.mirrors[m] && heap.shadow[m].empty())heap.shadow[m].assign(heap.mirrors[m]->desc.width,0);
                        for(const auto i:pending){
                            const auto entry=d3d12_read_descriptor(bridge,heap,i);
                            const bool uav=entry.type==D3D12State::Descriptor::Type::Unordered;GraphicsView view;
                            std::array<std::uint64_t,2> texture{},buffer{};std::shared_ptr<void> keep,unused;
                            if(heap.type==1){
                                // 取樣器堆積：鏡像 0 每項為取樣器資源 ID。
                                const auto sampler=entry.type==D3D12State::Descriptor::Type::Sampler?entry.sampler():nullptr;
                                if(!native.graphics_sampler_descriptor(sampler,texture[0],keep))texture[0]=0;
                                buffer[0]=sampler?native.graphics_sampler_flags(sampler):0U; // 鏡像 1：MIN／MAX 縮減模擬旗標（綁定種類 13）。
                            }else if(entry.type==D3D12State::Descriptor::Type::Constant){
                                // CBV：緩衝鏡像放上層緩衝位址＋位移與大小（只在 CBV 鏡像開啟後解析）。
                                native.graphics_descriptor(GraphicsView{},6,texture,keep);
                                if(heap.constant_mirror)mirror_constant(entry.address,entry.size,view);
                                tag_mirror(i,constant_owner(entry.address,view));
                                if(!view.resource || !native.graphics_descriptor(view,8,buffer,unused))buffer={};
                            }else{
                            // 描述元可指向已釋放的資源（GPU 未存取即合法）：視為空描述元，不中止整批重播。
                            auto* const live=entry.resource?resource_of(entry.resource):nullptr;tag_mirror(i,live);
                            if((entry.type==D3D12State::Descriptor::Type::Shader || uav) && live){
                                auto& resource=*live;view=entry.view();view.resource=resource.dimension==1?gpu_resource_of(resource,entry.resource,view.first,view.count?view.count:UINT64_MAX,"mirror"):resource.gpu;}
                            if(!native.graphics_descriptor(view,uav?7U:6U,texture,keep))native.graphics_descriptor(GraphicsView{},6,texture,keep);
                            if(!native.graphics_descriptor(view,uav?9U:8U,buffer,unused))buffer={};
                            }
                            put(heap.shadow[0],std::size_t{i}*8,texture[0]);put(heap.shadow[1],std::size_t{i}*16,buffer[0]);put(heap.shadow[1],std::size_t{i}*16+8,buffer[1]&UINT32_MAX);
                            if(heap.counter_mirror){std::array<std::uint64_t,2> counter{};std::shared_ptr<void> counter_keep;const auto view_counter=counter_view(entry);
                                if(!view_counter.resource || !native.graphics_descriptor(view_counter,9,counter,counter_keep))counter={};
                                put(heap.shadow[2],std::size_t{i}*16,counter[0]);put(heap.shadow[2],std::size_t{i}*16+8,counter[1]&UINT32_MAX);}
                            if(heap.typed_mirror){put(heap.shadow[3],std::size_t{i}*16,texture[0]);put(heap.shadow[3],std::size_t{i}*16+8,heap.type==1 || entry.type==D3D12State::Descriptor::Type::Constant?0:texture[1]);}
                            heap.keep[i]=std::move(keep);
                        }
                        // 有依序改寫的項目時整批依序寫入，區段內合併的鄰近項目也一併記為依序。
                        const bool batch_ordered=std::any_of(pending.begin(),pending.end(),in_order);std::vector<std::uint32_t> written_ordered;
                        // 只寫回變動項目所在的連續區段（間隔不超過 256 項的變動合併為一段），不再每次整份上傳兩份鏡像。
                        const auto write_run=[&](std::uint32_t begin,std::uint32_t end){
                            // 被改寫的描述元依 D3D12 規範不會被在途命令引用（見影子緩衝上傳），鏡像直接寫入，與實體驅動的描述元堆積相同。
                            for(unsigned m=0;m<4;++m){if(m>=mirror_count && !(m==3 && heap.typed_mirror))continue;const std::uint32_t stride=m?16U:8U;GraphicsView view{heap.mirrors[m]};view.first=begin*stride;view.count=(end-begin)*stride;
                                const auto bytes=std::span<const std::uint8_t>(heap.shadow[m]).subspan(view.first,view.count);
                                if(d3d12_direct_uploads() && !batch_ordered)native.graphics_write_unused(view,bytes);else native.graphics_write(view,bytes,view.count,view.count);}
                            if(batch_ordered)for(auto i=begin;i<end;++i)written_ordered.push_back(i);
                        };
                        std::uint32_t run_begin=0,run_end=0;
                        for(const auto i:pending){
                            if(run_end && i<=run_end+256){run_end=std::max(run_end,i+1);continue;}
                            if(run_end)write_run(run_begin,run_end);
                            run_begin=i;run_end=i+1;
                        }
                        if(run_end)write_run(run_begin,run_end);
                        note_ordered(written_ordered);
                    };
                    // 描述元表：依著色器的 (類型, space, register) 找到根簽章中涵蓋它的描述元表範圍，換算成鏡像位置。
                    // visibility：目前綁定階段的 D3D12_SHADER_VISIBILITY（VS＝1、PS＝5）；0 表示 compute，所有根參數皆可見。
                    // UAV 計數器：描述元帶 pCounterResource 時解析計數器緩衝與位移，並記為本次寫入的資源。
                    const auto attach_counter=[&](GraphicsView& view,const Descriptor& entry){
                        if(!entry.data || !entry.data->counter)return;
                        auto* const counter=resource_of(entry.data->counter);if(!counter || entry.data->counter_offset+4>counter->width)return;
                        view.counter=gpu_resource_of(*counter,entry.data->counter,entry.data->counter_offset,4,"counter");
                        view.counter_offset=static_cast<std::uint32_t>(entry.data->counter_offset);written.insert(entry.data->counter);
                        if(order_window())std::fprintf(stderr,"d3d12_order 計數器 資源=%llx 計數器=%llx+%llu\n",static_cast<unsigned long long>(entry.resource),static_cast<unsigned long long>(entry.data->counter),static_cast<unsigned long long>(entry.data->counter_offset));
                    };
                    // 計數器鏡像第一次開啟時整個堆積標為待更新（計數器隨 UAV 描述元寫入而標記）。
                    // 型別化緩衝表第一次開啟時整個堆積標為待更新。
                    const auto enable_typed_mirror=[&](D3D12State::Heap& heap){
                        if(heap.type!=0 || heap.typed_mirror)return;std::atomic_ref<bool>(heap.typed_mirror).store(true,std::memory_order_seq_cst);D3D12State::mark_dirty_range(heap,0,heap.count);
                    };
                    const auto enable_counter_mirror=[&](D3D12State::Heap& heap){
                        if(heap.type!=0 || heap.counter_mirror)return;std::atomic_ref<bool>(heap.counter_mirror).store(true,std::memory_order_seq_cst);D3D12State::mark_dirty_range(heap,0,heap.count);
                    };
                    // CBV 鏡像第一次開啟時整個堆積標為待更新（之後由寫入端逐項標記）。
                    const auto enable_constant_mirror=[&](D3D12State::Heap& heap){
                        if(heap.type!=0 || std::atomic_ref<bool>(heap.constant_mirror).load(std::memory_order_seq_cst))return;
                        std::atomic_ref<bool>(heap.constant_mirror).store(true,std::memory_order_seq_cst);D3D12State::mark_dirty_range(heap,0,heap.count);
                    };
                    const auto bind_tables=[&](GraphicsStage& stage,Roots& roots,std::uint32_t visibility,const D3D12BindPlan& plan){
                        stage.tables.clear();if(!stage.shader)return;
                        for(const auto& planned:plan.tables){
                            const auto& b=stage.shader->bindings[planned.binding];
                            // 表鏡像：6／7 貼圖與 11 取樣器每項 8 位元組（鏡像 0），8／9 緩衝與 10 CBV 每項 16 位元組（鏡像 1），12 UAV 計數器每項 16 位元組（鏡像 2），
                            // 13 取樣器縮減旗標每項 16 位元組（取樣器堆積的鏡像 1）。
                            const bool buffer_table=(b.type>=8 && b.type<=10) || b.type==13;const bool typed_table=(b.type==6 || b.type==7) && b.typed_array;const unsigned mirror_index=b.type==12?2U:buffer_table?1U:typed_table?3U:0U;const std::uint64_t stride=mirror_index?16U:8U;
                            // SM6.6 直接索引堆積：保留 space，綁定目前設定的堆積鏡像、偏移 0（索引即堆積位置）。
                            if(planned.direct){
                                const bool sampler=b.space>=0xffff8000U;auto* const heap=bound_heaps[sampler?1:0];
                                if(!heap || heap->dirty.empty())throw std::invalid_argument(sampler?"著色器直接索引取樣器堆積，但沒有設定可見的取樣器堆積":"著色器直接索引描述元堆積，但沒有設定可見的 CBV_SRV_UAV 堆積");
                                if(b.type==10)enable_constant_mirror(*heap);
                                if(b.type==12)enable_counter_mirror(*heap);
                                if(typed_table)enable_typed_mirror(*heap);
                                refresh_mirror(*heap);
                                stage.tables.push_back(GraphicsDescriptorTable{b.type,b.space,b.slot,heap->mirrors[mirror_index],0,{}});
                                continue;
                            }
                            bool bound=false;
                            for(auto at=planned.table_begin;at<planned.table_end && !bound;++at){
                                const auto& candidate=plan.candidates[at];const auto index=candidate.parameter;
                                const auto base=roots.tables[index];if(!base)continue;
                                {
                                    if(const auto [found_heap,start]=heap_at(base,true);found_heap && !found_heap->dirty.empty()){auto& heap=*found_heap;(void)start;
                                        const auto first=(base-heap.gpu)/descriptor_size+candidate.offset;
                                        if(first>=heap.count)throw std::invalid_argument("描述元表超出堆積範圍");
                                        if(b.type==10)enable_constant_mirror(heap);
                                        if(b.type==12)enable_counter_mirror(heap);
                                        if(typed_table)enable_typed_mirror(heap);
                                        refresh_mirror(heap);
                                        GraphicsDescriptorTable table{b.type,b.space,b.slot,heap.mirrors[mirror_index],first*stride,{}};
                                        // 診斷（X64ARM_TRACE_D3D12_TABLE_SPACE=<space>）：該 space 的表基底、堆積與前 4 項描述元的型別／資源（前 40 次）。
                                        if(static const char* const table_space=std::getenv("X64ARM_TRACE_D3D12_TABLE_SPACE");table_space && b.space==std::strtoul(table_space,nullptr,0) && !visibility){
                                            static std::atomic<unsigned> printed{0};
                                            // 前 12 次，之後只在第一項不是結構化緩衝 SRV 時印出（最多 60 次）：分辨「根表指到舊位置」與「鏡像沒更新」。
                                            static std::atomic<unsigned> anomalies{0};
                                            const auto head=d3d12_read_descriptor(bridge,heap,first);
                                            bool anomaly=head.type!=D3D12State::Descriptor::Type::Shader || !head.view().stride;
                                            // 鏡像核對：同步讀回緩衝鏡像的這一項，與由堆積描述元重新計算的值比較（只在診斷開關下，很慢）。
                                            std::string mismatch;
                                            if(mirror_index==1 && head.type==D3D12State::Descriptor::Type::Shader && head.resource){
                                                if(auto* const live=resource_of(head.resource);live && live->dimension==1){
                                                    auto view=head.view();view.resource=gpu_resource_of(*live,head.resource,view.first,view.count?view.count:UINT64_MAX,"mirror");
                                                    std::array<std::uint64_t,2> expected{};std::shared_ptr<void> keep;
                                                    if(view.resource && native.graphics_descriptor(view,8,expected,keep)){
                                                        const auto contents=native.graphics_read(GraphicsView{heap.mirrors[1]});
                                                        std::array<std::uint64_t,2> actual{};if(first*16+16<=contents.size())std::memcpy(actual.data(),contents.data()+first*16,16);
                                                        if(actual[0]!=expected[0] || actual[1]!=(expected[1]&UINT32_MAX)){
                                                            char text[480];std::snprintf(text,sizeof text," 鏡像不符 slot=%llu 鏡像=%llx/%llu 應為=%llx/%llu dirty=%u any=%d 上次更新=%02x",static_cast<unsigned long long>(first),
                                                                static_cast<unsigned long long>(actual[0]),static_cast<unsigned long long>(actual[1]),static_cast<unsigned long long>(expected[0]),
                                                                static_cast<unsigned long long>(expected[1]),static_cast<unsigned>(heap.dirty[first]),heap.any_dirty?1:0,
                                                                static_cast<unsigned>(d3d12_mirror_history(&heap,heap.count)[first]));
                                                            {char more[120];const auto tail=d3d12_mirror_written(heap.mirrors[0].get(),heap.count)[first];
                                                                std::snprintf(more,sizeof more," 寫入值=%llx 前端序號=%llu 編碼序號=%llu stride=%llu 有資源=%llu kind=%llu",static_cast<unsigned long long>(d3d12_mirror_written(heap.mirrors[1].get(),heap.count)[first]),
                                                                    static_cast<unsigned long long>(d3d12_mirror_written(&heap,heap.count)[first]),static_cast<unsigned long long>(tail>>16),
                                                                    static_cast<unsigned long long>((tail>>8)&0xff),static_cast<unsigned long long>(tail&1),static_cast<unsigned long long>((tail>>4)&0xf));
                                                                std::strncat(text,more,sizeof text-std::strlen(text)-1);}
                                                            mismatch=text;anomaly=true;
                                                        }
                                                    }
                                                }
                                            }
                                            if(const auto n=printed.fetch_add(1,std::memory_order_relaxed);n<12 || (anomaly && anomalies.fetch_add(1,std::memory_order_relaxed)<60)){
                                                std::string items;
                                                for(std::uint64_t k=0;k<4 && first+k<heap.count;++k){const auto entry=d3d12_read_descriptor(bridge,heap,first+k);
                                                    const auto* const live=entry.resource?resource_of(entry.resource):nullptr;const auto& view=entry.view();
                                                    items+=" ["+std::to_string(first+k)+"]t"+std::to_string(static_cast<int>(entry.type))+":"+std::to_string(entry.resource)+
                                                        "(live="+std::to_string(live?1:0)+" dim="+std::to_string(live?live->dimension:0U)+" w="+std::to_string(live?live->width:0)+
                                                        " first="+std::to_string(view.first)+" count="+std::to_string(view.count)+" stride="+std::to_string(view.stride)+
                                                        " fl="+std::to_string(view.flags)+" fmt="+std::to_string(view.format)+" size="+std::to_string(entry.size)+")";}
                                                std::fprintf(stderr,"[d3d12_table] space=%u param=%u base=%llx heap_gpu=%llx heap_count=%u visible=%d first=%llu%s%s\n",b.space,index,
                                                    static_cast<unsigned long long>(base),static_cast<unsigned long long>(heap.gpu),heap.count,heap.visible?1:0,
                                                    static_cast<unsigned long long>(first),mismatch.c_str(),items.c_str());
                                            }
                                        }
                                        // 有界小表（含超出 u7／8 張讀寫紋理而改走表的離散 UAV）：逐項解析資源，讓後端宣告使用並追蹤寫入。
                                        if(b.count && b.count<=16)for(std::uint64_t k=0;k<b.count && first+k<heap.count;++k){
                                            Descriptor decoded;
                                            const auto& entry=d3d12_descriptor_value(heap,first+k,decoded);
                                            if((entry.type!=D3D12State::Descriptor::Type::Shader && entry.type!=D3D12State::Descriptor::Type::Unordered) || !entry.resource)continue;
                                            auto* const live=resource_of(entry.resource);if(!live)continue;
                                            auto& resource=*live;auto view=entry.view();view.resource=resource.dimension==1?gpu_resource_of(resource,entry.resource,view.first,view.count?view.count:UINT64_MAX,"mirror"):resource.gpu;
                                            if(entry.type==D3D12State::Descriptor::Type::Unordered)attach_counter(view,entry);
                                            table.views.push_back(view);if(entry.type==D3D12State::Descriptor::Type::Unordered)written.insert(entry.resource);
                                        }
                                        stage.tables.push_back(std::move(table));bound=true;
                                    }
                                }
                            }
                            // 改走單項表的離散緩衝（暫存器超出共用後端 UAV 槽）也可能來自根 SRV／UAV 描述元：
                            // 把根描述元的緩衝寫成一筆 16 位元組記錄，當作單項表綁定。
                            for(auto at=planned.root_begin;at<planned.root_end && !bound;++at){
                                    const auto index=plan.candidates[at].parameter;const bool uav=b.type==9;
                                    GraphicsView view;
                                    if(const auto [object,offset]=replay_resource_at(roots.views[index]);object){
                                        auto* const found_resource=resource_of(object);if(!found_resource)throw std::out_of_range("根參數資源不存在");auto& resource=*found_resource;
                                        view=GraphicsView{gpu_resource_of(resource,object,offset,UINT64_MAX,"root_record")};view.first=static_cast<std::uint32_t>(offset);
                                        view.count=static_cast<std::uint32_t>(resource.width-offset);view.format=42;view.stride=graphics_view_stride_unknown;
                                        if(uav)written.insert(object);
                                    }
                                    if(record_arena_used+256U>record_arena_size){
                                        GraphicsResourceDesc d;d.dimension=1;d.width=record_arena_size;d.bind=0x8c;record_arena=native.graphics_resource(d);record_arena_used=0;
                                    }
                                    GraphicsView record_at{record_arena};record_at.first=record_arena_used;record_at.count=16;record_arena_used+=256U;
                                    native.graphics_post([at=record_at,view,type=b.type](NativeGraphics& backend){
                                        std::array<std::uint64_t,2> record{};std::shared_ptr<void> keep;
                                        if(!view.resource || !backend.graphics_descriptor(view,type,record,keep))record={};
                                        const std::uint64_t entry[2]{record[0],record[1]&UINT32_MAX};
                                        backend.graphics_write_unused(at,std::span(reinterpret_cast<const std::uint8_t*>(entry),16));
                                    });
                                    GraphicsDescriptorTable table{b.type,b.space,b.slot,record_arena,record_at.first,{}};
                                    if(view.resource)table.views.push_back(view);
                                    stage.tables.push_back(std::move(table));bound=true;
                                }
                            if(!bound)throw std::invalid_argument("著色器描述元表在根簽章中沒有對應範圍");
                        }
                    };
                    // 根參數 → 共用後端的 b／t／u／s 暫存器槽（register space 0）；非零 space 與大陣列走描述元表。
                    // extent 記錄 bind 寫入過的槽位上限（不含），重用繪製狀態時只清除這段範圍。
                    const auto bind_planned=[&](GraphicsStage& stage,Roots& roots,const D3D12State::RootSignature& signature,std::uint32_t visibility,const D3D12BindPlan& plan,StageExtent* extent,std::uint64_t since){
                        const auto touch=[&](std::size_t StageExtent::*field,std::size_t reg){if(extent)extent->*field=std::max(extent->*field,reg+1);};
                        // since：上一次綁定時的根參數序號，0＝全部重做。沒有變動的參數沿用原結果，變動者先清空自己的槽位再解析。
                        const auto changed=[&](std::uint32_t index){return !since || roots.versions[index]>since;};
                        if(!since || std::any_of(plan.candidates.begin(),plan.candidates.end(),[&](const auto& candidate){return changed(candidate.parameter);}))bind_tables(stage,roots,visibility,plan);
                        using Target=D3D12BindPlan::Target;
                        struct Late {std::uint32_t cls{},slot{};GraphicsView view;std::shared_ptr<GraphicsResource> buffer;std::uint32_t offset{};std::shared_ptr<GraphicsSampler> sampler;};
                        std::vector<Late> late;
                        const auto put_constant=[&](const Target& place,const std::shared_ptr<GraphicsResource>& buffer,std::uint32_t offset){
                            if(place.slot>=stage.constants.size())return;
                            if(place.late){late.push_back({0,place.slot,{},buffer,offset,{}});return;}
                            stage.constants[place.slot]=buffer;stage.constant_offsets[place.slot]=offset;touch(&StageExtent::constants,place.slot);
                        };
                        const auto put_view=[&](const Target& place,bool uav,const GraphicsView& view){
                            if(place.slot>=(uav?stage.unordered.size():stage.resources.size()))return;
                            if(place.late){late.push_back({uav?3U:1U,place.slot,view,{},0,{}});return;}
                            if(uav){stage.unordered[place.slot]=view;touch(&StageExtent::unordered,place.slot);}
                            else {stage.resources.edit(place.slot)=view;touch(&StageExtent::resources,place.slot);}
                        };
                        const auto put_sampler=[&](const Target& place,const std::shared_ptr<GraphicsSampler>& sampler){
                            if(place.slot>=stage.samplers.size())return;
                            if(place.late){late.push_back({2,place.slot,{},{},0,sampler});return;}
                            stage.samplers[place.slot]=sampler;touch(&StageExtent::samplers,place.slot);
                        };
                        const auto vacate=[&](std::uint32_t cls,std::uint32_t slot){
                            if(cls==0){stage.constants[slot].reset();stage.constant_offsets[slot]=0;}
                            else if(cls==1)stage.resources.clear(slot);
                            else if(cls==2)stage.samplers[slot].reset();
                            else stage.unordered[slot]={};
                        };
                        std::uint64_t resolved=0;
                        for(const auto& step:plan.steps){
                            const auto index=step.parameter;const auto& parameter=signature.parameters[index];const auto place=step.place;
                            if(since){
                                if(roots.versions[index]<=since)continue;
                                if(step.kind==D3D12BindPlan::Kind::Range)for(auto at=step.begin;at<step.end;++at)vacate(step.cls,plan.items[at].place.slot);
                                else vacate(step.cls,place.slot);
                            }
                            ++resolved;
                            if(step.kind==D3D12BindPlan::Kind::Values){
                                const auto& values=index<roots.constants.size()?roots.constants[index]:std::vector<std::uint8_t>{};
                                const auto size=(std::max<std::size_t>(std::size_t{parameter.values}*4,values.size())+15U)&~std::size_t{15};
                                if(size>constant_arena_size)throw std::invalid_argument("根常數超過暫存區大小");
                                if(constant_arena_used+size>constant_arena_size){
                                    GraphicsResourceDesc d;d.dimension=1;d.width=constant_arena_size;d.bind=4;constant_arena=native.graphics_resource(d);constant_arena_used=0;
                                }
                                thread_local std::vector<std::uint8_t> padded;padded.assign(size,0);std::copy(values.begin(),values.end(),padded.begin());
                                // 診斷：傾印那一幀列出每次根常數解析的內容（前 64 位元組，32 位元字）。
                                if(pass_active){std::string words;char cell[12];for(std::size_t i=0;i+4<=padded.size() && i<64;i+=4){std::uint32_t word;std::memcpy(&word,padded.data()+i,4);std::snprintf(cell,sizeof cell,"%x ",word);words+=cell;}
                                    std::fprintf(stderr,"[d3d12_pass_rc] seq=%u 參數=%u b%u 階段=%u 位元組=%zu 字=%s\n",d3d12_pass_stats().sequence.load(std::memory_order_relaxed),index,parameter.reg,visibility,values.size(),words.c_str());}
                                GraphicsView slot{constant_arena};slot.first=constant_arena_used;slot.count=static_cast<std::uint32_t>(size);native.graphics_write_unused(slot,padded);
                                put_constant(place,constant_arena,constant_arena_used);
                                constant_arena_used+=static_cast<std::uint32_t>((size+255U)&~std::size_t{255});
                            }else if(step.kind==D3D12BindPlan::Kind::Constant){
                                if(const auto address=roots.views[index];address){const auto [buffer,at]=constant_view(address,0);put_constant(place,buffer,at);}
                            }else if(step.kind==D3D12BindPlan::Kind::View){
                                const bool uav=step.cls==3;
                                const auto [object,offset]=replay_resource_at(roots.views[index]);if(!object)continue;auto* const found_resource=resource_of(object);
                                if(!found_resource)throw std::out_of_range("根參數資源不存在");auto& resource=*found_resource;
                                GraphicsView view{gpu_resource_of(resource,object,offset,UINT64_MAX,"root_view")};view.first=static_cast<std::uint32_t>(offset);view.count=static_cast<std::uint32_t>(resource.width-offset);view.format=42;view.stride=graphics_view_stride_unknown;
                                if(pass_active)std::fprintf(stderr,"[d3d12_pass_rv] seq=%u 參數=%u %s%u 階段=%u 資源=%llx 位移=%llu 客體=%llx 後端=%p\n",d3d12_pass_stats().sequence.load(std::memory_order_relaxed),index,uav?"u":"t",parameter.reg,visibility,
                                    static_cast<unsigned long long>(object),static_cast<unsigned long long>(offset),static_cast<unsigned long long>(resource.cpu?resource.cpu+offset:0),static_cast<const void*>(view.resource.get()));
                                put_view(place,uav,view);if(uav)written.insert(object);
                            }else{
                                const auto base=roots.tables[index];if(!base)continue;
                                {
                                    const auto& range=parameter.ranges[step.range];const std::uint32_t cls=step.cls;
                                    // 範圍內的描述元屬於同一個堆積：只查一次堆積，逐項以索引取用（超出堆積的項目視為空）。
                                    const auto [range_heap,range_first]=heap_at(base+std::uint64_t{range.offset}*descriptor_size,true);if(!range_heap)continue;
                                    std::uint64_t visited=0;
                                    const auto visit=[&](std::uint32_t i,const Target& place){
                                        if(range_first+i>=range_heap->count)return;
                                        ++visited;Descriptor decoded;
                                        const auto entry=&d3d12_descriptor_value(*range_heap,range_first+i,decoded);
                                        if(cls==2){put_sampler(place,entry->sampler());return;}
                                        if(cls==0){if(entry->address){const auto [buffer,at]=constant_view(entry->address,entry->size);put_constant(place,buffer,at);}return;}
                                        if(!entry->resource)return;auto view=entry->view();auto* const found_resource=resource_of(entry->resource);if(!found_resource)throw std::out_of_range("描述元表資源不存在");
                                        auto& resource=*found_resource;view.resource=resource.dimension==1?gpu_resource_of(resource,entry->resource,view.first,view.count?view.count:UINT64_MAX,"table"):resource.gpu;
                                        if(cls==3)attach_counter(view,*entry);
                                        // 診斷：傾印那一幀列出描述元表內的緩衝 view（資源、範圍、客體位址與內容雜湊／前 16 個浮點數；GPU 端緩衝沒有客體位址）。
                                        if(pass_active && resource.dimension==1){
                                            const auto guest_at=resource.cpu_address(view.first);
                                            std::string floats;std::uint64_t content_hash=0;
                                            if(guest_at)try{
                                                const auto content=bytes(guest_at,static_cast<std::size_t>(std::min<std::uint64_t>({std::uint64_t{view.count?view.count:256U},1024,65536-view.first%65536})));
                                                content_hash=UINT64_C(1469598103934665603);for(const auto byte:content)content_hash=(content_hash^byte)*UINT64_C(1099511628211);
                                                // 4 KiB 以內的小範圍（實例清單等）印出完整的 32 位元字，其餘只印開頭 16 個浮點數。
                                                char cell[24];
                                                if(view.count && view.count<=4096){
                                                    const auto whole=content.size()>=view.count?std::vector<std::uint8_t>{}:bytes(guest_at,view.count);const auto& all=whole.empty()?content:whole;
                                                    floats="字 ";for(std::size_t k=0;k+4<=all.size();k+=4){std::uint32_t word;std::memcpy(&word,all.data()+k,4);std::snprintf(cell,sizeof cell,"%x ",word);floats+=cell;}
                                                }else for(std::size_t k=0;k+4<=content.size() && k<64;k+=4){float value;std::memcpy(&value,content.data()+k,4);std::snprintf(cell,sizeof cell,"%.5g ",static_cast<double>(value));floats+=cell;}
                                            }catch(const std::exception&){floats="讀取失敗";}
                                            std::fprintf(stderr,"[d3d12_pass_tv] seq=%u 參數=%u %s%u 階段=%u 描述元=%llu 資源=%llx 寬=%llu heap=%u 共享=%d 別名=%d 磚=%zu 起點=%u 長度=%u 列距=%u 客體=%llx 後端=%p 雜湊=%016llx 浮點=%s\n",d3d12_pass_stats().sequence.load(std::memory_order_relaxed),index,cls==3?"u":"t",range.base+i,visibility,
                                                static_cast<unsigned long long>(range_first+i),static_cast<unsigned long long>(entry->resource),static_cast<unsigned long long>(resource.width),resource.heap_type,resource.host_shared?1:0,resource.reserved && resource.reserved->tile_alias?1:0,resource.reserved?resource.reserved->cpu_tiles.size():std::size_t{0},view.first,view.count,view.stride,static_cast<unsigned long long>(guest_at),static_cast<const void*>(view.resource.get()),
                                                static_cast<unsigned long long>(content_hash),floats.c_str());
                                        }
                                        if(static const char* const space_text=std::getenv("X64ARM_TRACE_D3D12_BIND_SPACE");space_text && range.space==std::strtoull(space_text,nullptr,0))
                                            std::fprintf(stderr,"d3d12_bind shader_ptr=%p parameter=%u class=%u space=%u reg=%u slot=%u table=%llx range_offset=%u range_base=%u range_count=%u heap_cpu=%llx heap_gpu=%llx descriptor_index=%llu descriptor_type=%u resource=%llx gpu_ptr=%p view_format=%u resource_format=%u width=%llu height=%u\n",
                                                static_cast<void*>(stage.shader.get()),index,cls,range.space,range.base+i,place.slot,static_cast<unsigned long long>(base),range.offset,range.base,range.count,
                                                static_cast<unsigned long long>(range_heap->cpu),static_cast<unsigned long long>(range_heap->gpu),static_cast<unsigned long long>(range_first+i),
                                                static_cast<unsigned>(entry->type),static_cast<unsigned long long>(entry->resource),static_cast<void*>(resource.gpu.get()),view.format,resource.format,
                                                static_cast<unsigned long long>(resource.width),resource.height);
                                        put_view(place,cls==3,view);if(cls==3)written.insert(entry->resource);
                                        return;
                                    };
                                    for(auto at=step.begin;at<step.end;++at){const auto& item=plan.items[at];visit(item.offset,item.place);}
                                    if(D3D12Submitter::tracing() && d3d12_submitter_)d3d12_submitter_->stats.table_entries.fetch_add(visited,std::memory_order_relaxed);
                                }
                            }
                        }
                        if(D3D12Submitter::tracing() && d3d12_submitter_){d3d12_submitter_->stats.bind_steps.fetch_add(plan.steps.size(),std::memory_order_relaxed);d3d12_submitter_->stats.bind_resolved.fetch_add(resolved,std::memory_order_relaxed);}
                        for(const auto& item:late){
                            if(item.cls==0){stage.constants[item.slot]=item.buffer;stage.constant_offsets[item.slot]=item.offset;touch(&StageExtent::constants,item.slot);}
                            else if(item.cls==1){stage.resources.edit(item.slot)=item.view;touch(&StageExtent::resources,item.slot);}
                            else if(item.cls==2){stage.samplers[item.slot]=item.sampler;touch(&StageExtent::samplers,item.slot);}
                            else {stage.unordered[item.slot]=item.view;touch(&StageExtent::unordered,item.slot);}
                        }
                        if(!since)for(const auto& item:plan.samplers){stage.samplers[item.slot]=signature.samplers[item.index].sampler;touch(&StageExtent::samplers,item.slot);}
                    };
                    // X64ARM_D3D12_BIND_REUSE=0：每次繪製都把全部根參數重新綁定（對照用）。
                    const auto bind=[&](GraphicsStage& stage,const std::shared_ptr<GraphicsShader>& shader,Roots& roots,const D3D12State::RootSignature& signature,std::uint32_t visibility,D3D12State::Pipeline& owner,unsigned slot=UINT32_MAX){
                        static const bool reuse=[]{const auto* text=std::getenv("X64ARM_D3D12_BIND_REUSE");return !text || std::string_view(text)!="0";}();
                        const bool graphics=slot<draw_extents.size();StageExtent* const extent=graphics?&draw_extents[slot]:nullptr;
                        auto& plan=owner.plans[visibility&7U];
                        if(!plan || plan->shader!=shader || plan->root!=signature.serial){
                            // 著色器、根簽章與可見度相同的管線共用同一份計畫，切換管線時也能沿用綁定結果。
                            auto& shared=bridge.bind_plans[{shader.get(),signature.serial,visibility}];plan=shared.lock();
                            if(!plan){GraphicsStage probe;probe.shader=shader;plan=d3d12_make_bind_plan(probe,signature,visibility);shared=plan;
                                if(bridge.bind_plans.size()>=bridge.bind_plan_limit){std::erase_if(bridge.bind_plans,[](const auto& entry){return entry.second.expired();});bridge.bind_plan_limit=std::max<std::size_t>(4096,bridge.bind_plans.size()*2);}}
                        }
                        std::uint64_t since=0;
                        if(graphics){
                            auto& last=draw_bindings[slot];
                            if(reuse && !pass_active && plan->separate && last.plan==plan && last.epoch==bind_epoch)since=last.version;
                            else {clear_stage(stage,*extent);stage.shader=shader;}
                            last.plan.reset(); // 中途丟出例外時不沿用只做一半的結果
                        }else stage.shader=shader;
                        bind_planned(stage,roots,signature,visibility,*plan,extent,since);
                        if(graphics)draw_bindings[slot]={plan,bind_epoch,roots.changes};
                    };
                    const auto signature_of=[&](const Roots& roots)->const D3D12State::RootSignature&{
                        const auto p=bridge.pipelines.find(pipeline);const auto r=bridge.roots.find(roots.root?roots.root:p!=bridge.pipelines.end()?p->second.root:0);
                        if(r==bridge.roots.end())throw std::invalid_argument("缺少根簽章");return r->second;
                    };
                    const auto read_buffer=[&](std::uint64_t object,std::uint64_t offset,std::uint64_t length){
                        const auto& r=bridge.resources.at(object);
                        if(r.dimension!=1 || offset>r.width || length>r.width-offset)throw std::invalid_argument("ExecuteIndirect 緩衝範圍無效");
                        if(r.cpu)return bytes(r.cpu+offset,static_cast<std::size_t>(length));
                        count_sync("indirect_or_predicate");native.graphics_flush(true);auto data=native.graphics_read(GraphicsView{r.gpu});
                        if(offset>data.size() || length>data.size()-offset)throw std::invalid_argument("ExecuteIndirect GPU 回讀範圍無效");
                        return std::vector<std::uint8_t>(data.begin()+static_cast<std::ptrdiff_t>(offset),data.begin()+static_cast<std::ptrdiff_t>(offset+length));
                    };
                    bool predicate_skip=false,predicate_traced=false,in_bundle=false;
                    // 來源在 GPU 的述詞：SetPredication 當下由 GPU 快照成 0（略過）／0xFFFFFFFF（執行）。間接參數以它當計數遮罩，緩衝複製與清除由
                    // 運算核心判斷，CPU 不等前面的 GPU 工作。述詞化不了的命令才等 GPU 取得結果，之後同一範圍改由 predicate_skip 決定。
                    std::shared_ptr<GraphicsResource> predicate_gpu;
                    const auto resolve_predicate=[&]{
                        if(!predicate_gpu)return;
                        count_sync("indirect_or_predicate");native.graphics_flush(true);const auto data=native.graphics_read(GraphicsView{predicate_gpu});
                        std::uint32_t live=0;if(data.size()<sizeof(live))throw std::invalid_argument("述詞回讀範圍無效");
                        std::memcpy(&live,data.data(),sizeof(live));predicate_skip=!live;predicate_gpu.reset();
                    };
                    const auto clear_view=[&](const GraphicsView& view,const std::array<float,4>& values,std::uint32_t flags,std::span<const std::uint8_t> rects){
                        if(!view.resource)return;
                        if(rects.empty())native.graphics_clear(view,values,flags|graphics_clear_tracked);
                        else{
                            std::vector<std::array<std::int32_t,4>> list(rects.size()/16);std::memcpy(list.data(),rects.data(),list.size()*16);
                            native.graphics_clear_rects(view,values,flags|graphics_clear_tracked,list);
                        }
                        tracked_clears.add(view.resource.get());std::erase(discarded,view.resource.get());
                    };
                    // 間接命令在執行時讀取，前面的 GPU 寫入／複製因此可產生命令與計數。
                    // 錄製的命令直接依序讀取；bundle 與間接命令展開的命令放 pending，排在目前位置之前執行（不整份複製命令清單）。
                    std::deque<D3D12State::Command> pending;const auto& recorded=program->commands;std::size_t cursor=0;D3D12State::Command held;
                    // 提交執行緒在清單內每 32 個命令檢查等待者：有人等圖形鎖（協調者的資源建立／釋放、DXGI 查詢、worker 的持鎖方法）
                    // 就讓出至多 0.2 ms。讓出期間表格可能增刪、物件位址可能被重用，恢復後清除資源指標與位址快取；
                    // 仍在使用的資源、堆積與管線依 D3D12 規範在 GPU 完成前不會釋放。
                    unsigned since_yield=0;
                    const auto yield_graphics=[&]{
                        if(!submit_job || ++since_yield<32 || !graphics_waiters().load(std::memory_order_relaxed) || !graphics_guard.owns_lock())return;
                        since_yield=0;graphics_guard.unlock();
                        const auto until=std::chrono::steady_clock::now()+std::chrono::microseconds(200);
                        while(graphics_waiters().load(std::memory_order_relaxed) && std::chrono::steady_clock::now()<until)host_yield();
                        lock_graphics(graphics_guard);
                        resource_slots.fill({});recent_ranges.fill({});uploaded.clear();++bind_epoch;
                    };
                    // ExecuteIndirect 計數遮罩批次：D3D12 規定參數與計數緩衝在 GPU 寫入後須經 barrier 轉為 INDIRECT_ARGUMENT 才可使用，
                    // 所以同一個 barrier（或清單開頭）之後、下一個 barrier 之前的計數型 ExecuteIndirect 可在段落開頭一次遮罩：
                    // 一個暫存緩衝、一個 compute 段落，避免每次 ExecuteIndirect 都打斷 render pass。形狀不符或批次失敗時逐筆處理。
                    static const std::uint32_t indirect_batch_limit=[] {const auto* text=std::getenv("X64ARM_D3D12_INDIRECT_COUNT_LIMIT");
                        return text?static_cast<std::uint32_t>(std::min<unsigned long long>(std::strtoull(text,nullptr,10),65536ULL)):1024U;}();
                    std::map<std::size_t,std::vector<std::size_t>> predicate_groups;std::unordered_map<std::size_t,std::pair<std::shared_ptr<GraphicsResource>,std::uint32_t>> predicate_masked;
                    std::map<std::size_t,std::vector<std::size_t>> mask_groups;std::unordered_map<std::size_t,std::pair<std::shared_ptr<GraphicsResource>,std::uint32_t>> masked_indirect;
                    if(indirect_batch_limit && (program->type==0 || program->type==2)){
                        std::size_t boundary=0,predicate_from=SIZE_MAX;
                        for(std::size_t i=0;i<recorded.size();++i){
                            const auto& rc=recorded[i];if(rc.op=="ResourceBarrier"sv){boundary=i+1;continue;}
                            if(rc.op=="SetPredication"sv){predicate_from=!rc.values.empty() && rc.values[0]?i+1:SIZE_MAX;continue;}
                            if(rc.op=="ClearState"sv){predicate_from=SIZE_MAX;continue;}
                            if(predicate_from!=SIZE_MAX){
                                // 直接繪製與派送的參數在錄製時已定，述詞一設好就能遮罩；間接參數可能在範圍內才寫入，等最近一個 barrier 之後。
                                if(rc.op=="DrawIndexedInstanced"sv || rc.op=="DrawInstanced"sv || rc.op=="Dispatch"sv || rc.op=="DispatchMesh"sv)predicate_groups[predicate_from].push_back(i);
                                else if(rc.op=="ExecuteIndirect"sv && rc.values.size()>=6)predicate_groups[std::max(predicate_from,boundary)].push_back(i);
                            }
                            if(rc.op!="ExecuteIndirect"sv || rc.values.size()<6 || !rc.values[4])continue;
                            const auto& rv=rc.values;const auto sig=bridge.signatures.find(rv[0]);const auto argument_entry=bridge.resources.find(rv[2]),count_entry=bridge.resources.find(rv[4]);
                            if(sig==bridge.signatures.end() || argument_entry==bridge.resources.end() || count_entry==bridge.resources.end() || sig->second.arguments.size()!=1)continue;
                            const auto type=sig->second.arguments.front().type;const auto maximum=static_cast<std::uint32_t>(rv[1]);
                            if(type>2 || (program->type==2)!=(type==2) || argument_entry->second.cpu || count_entry->second.cpu || argument_entry->second.dimension!=1 || count_entry->second.dimension!=1 ||
                               !maximum || maximum>indirect_batch_limit || (rv[3]&3) || (rv[5]&3) || rv[5]>UINT32_MAX-4 || rv[3]+std::uint64_t{maximum}*sig->second.stride>UINT32_MAX)continue;
                            mask_groups[boundary].push_back(i);
                        }
                    }
                    const auto encode_mask_group=[&](const std::vector<std::size_t>& group){
                        std::vector<GraphicsIndirectCountMask> jobs;jobs.reserve(group.size());std::uint64_t total=0;
                        for(const auto index:group){
                            const auto& rv=recorded[index].values;const auto& sig=bridge.signatures.at(rv[0]);const auto type=sig.arguments.front().type;
                            const auto words=type==2?3U:type==1?5U:4U;const auto maximum=static_cast<std::uint32_t>(rv[1]);
                            jobs.push_back({gpu_resource(rv[2]),static_cast<std::uint32_t>(rv[3]),sig.stride,words,maximum,gpu_resource(rv[4]),static_cast<std::uint32_t>(rv[5]),static_cast<std::uint32_t>(total),type==2});
                            total+=std::uint64_t{maximum}*words*4;if(total>UINT32_MAX)return;
                        }
                        GraphicsResourceDesc d;d.dimension=1;d.width=static_cast<std::uint32_t>(total);d.bind=0x88;d.misc=0x10;d.initialized=d.width;auto scratch=native.graphics_resource(d);
                        if(!native.graphics_indirect_count_masks(jobs,scratch))return;
                        for(std::size_t k=0;k<group.size();++k)masked_indirect.insert_or_assign(group[k],std::make_pair(scratch,jobs[k].target_offset));
                    };
                    // 述詞遮罩：把一筆繪製／派送的參數（直接命令用命令本身的參數，ExecuteIndirect 用參數緩衝或已依計數遮罩的 counted）加入 jobs，
                    // 回傳它在暫存緩衝的位移。連續的直接命令合成一筆工作。
                    const auto predicate_job=[&](const D3D12State::Command& command,const std::shared_ptr<GraphicsResource>& counted,std::uint32_t counted_offset,
                                                 std::vector<GraphicsIndirectCountMask>& jobs,std::uint64_t& total)->std::optional<std::uint32_t>{
                        const auto& values=command.values;const auto place=static_cast<std::uint32_t>(total);
                        if(command.op!="ExecuteIndirect"sv){
                            const auto words=command.op=="DrawIndexedInstanced"sv?5U:command.op=="DrawInstanced"sv?4U:3U;if(values.size()<words)return std::nullopt;
                            if(jobs.empty() || jobs.back().arguments || jobs.back().words!=words)jobs.push_back({nullptr,0,words*4,words,0,predicate_gpu,0,place,words==3});
                            auto& job=jobs.back();++job.maximum;for(unsigned i=0;i<words;++i)job.literal.push_back(static_cast<std::uint32_t>(values[i]));
                            total+=words*4U;return place;
                        }
                        const auto signature=bridge.signatures.find(values[0]);const auto argument=bridge.resources.find(values[2]);const auto maximum=static_cast<std::uint32_t>(values[1]);
                        if(signature==bridge.signatures.end() || argument==bridge.resources.end() || signature->second.arguments.size()!=1 || argument->second.cpu || !maximum)return std::nullopt;
                        const auto type=signature->second.arguments.front().type;if(type>2 && type!=10)return std::nullopt;
                        const auto words=type==1?5U:type==0?4U:3U;const auto span_bytes=std::uint64_t{maximum}*words*4;
                        if(total+span_bytes>(1U<<26) || values[3]+std::uint64_t{maximum}*signature->second.stride>UINT32_MAX)return std::nullopt;
                        if(counted)jobs.push_back({counted,counted_offset,words*4,words,maximum,predicate_gpu,0,place,words==3});
                        else jobs.push_back({gpu_resource(values[2]),static_cast<std::uint32_t>(values[3]),signature->second.stride,words,maximum,predicate_gpu,0,place,words==3});
                        total+=span_bytes;return place;
                    };
                    const auto predicate_encode=[&](std::span<const GraphicsIndirectCountMask> jobs,std::uint64_t total)->std::shared_ptr<GraphicsResource>{
                        if(jobs.empty())return {};
                        GraphicsResourceDesc d;d.dimension=1;d.width=static_cast<std::uint32_t>(total);d.bind=0x88;d.misc=0x10;d.initialized=d.width;auto scratch=native.graphics_resource(d);
                        return native.graphics_indirect_count_masks(jobs,scratch)?scratch:nullptr;
                    };
                    const auto encode_predicate_group=[&](const std::vector<std::size_t>& group){
                        std::vector<GraphicsIndirectCountMask> jobs;std::vector<std::pair<std::size_t,std::uint32_t>> places;std::uint64_t total=0;
                        for(const auto index:group){
                            const auto& command=recorded[index];std::shared_ptr<GraphicsResource> counted;std::uint32_t offset=0;
                            if(command.op=="ExecuteIndirect"sv && command.values[4]){
                                const auto prepared=masked_indirect.find(index);if(prepared==masked_indirect.end())continue;counted=prepared->second.first;offset=prepared->second.second;}
                            if(const auto place=predicate_job(command,counted,offset,jobs,total))places.emplace_back(index,*place);
                        }
                        if(const auto scratch=predicate_encode(jobs,total))for(const auto& [index,place]:places)predicate_masked.insert_or_assign(index,std::make_pair(scratch,place));
                    };
                    // 目前命令遮罩後的參數位置：錄製的命令多半已在範圍開頭整批遮罩，bundle 內的命令與整批失敗者單獨遮罩。後端不支援時為空。
                    const auto predicate_arguments=[&](const D3D12State::Command& command,std::size_t index,const std::shared_ptr<GraphicsResource>& counted={},std::uint32_t counted_offset=0)
                        ->std::pair<std::shared_ptr<GraphicsResource>,std::uint32_t>{
                        if(const auto prepared=predicate_masked.find(index);prepared!=predicate_masked.end())return prepared->second;
                        std::vector<GraphicsIndirectCountMask> jobs;std::uint64_t total=0;
                        if(!predicate_job(command,counted,counted_offset,jobs,total))return {};
                        return {predicate_encode(jobs,total),0U};
                    };
                    const auto predicated_copy=[&](std::uint64_t dst,std::uint64_t dst_offset,std::uint64_t src,std::uint64_t src_offset,std::uint64_t size){
                        const auto d=bridge.resources.find(dst),s=bridge.resources.find(src);
                        if(d==bridge.resources.end() || s==bridge.resources.end() || d->second.dimension!=1 || s->second.dimension!=1 || d->second.reserved || s->second.reserved ||
                           !d->second.gpu || (d->second.cpu && !d->second.host_shared) || !size || ((dst_offset|src_offset|size)&3) || dst_offset+size>UINT32_MAX || src_offset+size>UINT32_MAX)return false;
                        GraphicsPredicatedWrite write;write.target=d->second.gpu;write.target_offset=static_cast<std::uint32_t>(dst_offset);write.bytes=static_cast<std::uint32_t>(size);
                        write.source=gpu_resource(src,src_offset,size);write.source_offset=static_cast<std::uint32_t>(src_offset);
                        if(!native.graphics_predicated_write(write,predicate_gpu))return false;
                        if(d->second.host_shared)written.insert(dst);
                        return true;
                    };
                    while(!pending.empty() || cursor<recorded.size()){
                        yield_graphics();
                        const D3D12State::Command* current=&held;
                        if(pending.empty() && !mask_groups.empty())if(const auto group=mask_groups.find(cursor);group!=mask_groups.end()){encode_mask_group(group->second);mask_groups.erase(group);}
                        if(pending.empty() && !predicate_groups.empty())if(const auto group=predicate_groups.find(cursor);group!=predicate_groups.end()){if(predicate_gpu)encode_predicate_group(group->second);predicate_groups.erase(group);}
                        if(!pending.empty()){held=std::move(pending.front());pending.pop_front();}else current=&recorded[cursor++];
                        const auto& c=*current;if(trace_d3d12 || trace_graphics_errors)failed_op=std::string(c.op);
                        if(D3D12ReplayCost::enabled())D3D12ReplayCost::instance().mark(c.op);
                        const auto& v=c.values;const bool graphics=c.op.find("Graphics")!=std::string::npos;auto& roots=graphics?graphics_roots:compute_roots;
                        const auto ends=[&](std::string_view suffix){return c.op.ends_with(suffix);};
                        try{
                        if(lane){
                            // 轉換屏障在只有複製的通道內不需動作；別名屏障與其他命令改走共用佇列。
                            if(c.op=="ResourceBarrier"sv && (c.data.empty() || !(c.data[0]&4)))continue;
                            if(c.op!="CopyBufferRegion"sv && c.op!="CopyTextureRegion"sv && c.op!="CopyResource"sv && c.op!="SetMarker"sv && c.op!="BeginEvent"sv && c.op!="EndEvent"sv && c.op!="SetName"sv)leave_lane();
                        }
                        if(!c.op.starts_with("Draw") && !c.op.starts_with("DispatchMesh") && !c.op.starts_with("IASet") && !c.op.starts_with("RSSet") && !c.op.starts_with("OMSet") &&
                            !c.op.starts_with("SetGraphicsRoot") && !c.op.starts_with("SetComputeRoot") && c.op!="SetPipelineState"sv)++bind_epoch;
                        if(trace_frame_draws){
                            if(c.op=="DrawInstanced"sv || c.op=="DrawIndexedInstanced"sv){
                                if(predicate_skip)frame_draws[3].fetch_add(1,std::memory_order_relaxed);
                                else{frame_draws[0].fetch_add(1,std::memory_order_relaxed);const auto elements=v.size()>1?std::uint64_t{static_cast<std::uint32_t>(v[0])}*static_cast<std::uint32_t>(v[1]):0;
                                    if(!elements)frame_draws[4].fetch_add(1,std::memory_order_relaxed);frame_draws[5].fetch_add(elements,std::memory_order_relaxed);}
                            }
                            else if(c.op=="DrawIndirectGpu"sv || c.op=="DrawIndexedIndirectGpu"sv)frame_draws[1].fetch_add(1,std::memory_order_relaxed);
                            else if(c.op=="Dispatch"sv || c.op=="DispatchIndirectGpu"sv)frame_draws[2].fetch_add(1,std::memory_order_relaxed);
                        }
                        if(predicate_traced)++sync_reads["predicated:"+std::string(c.op)];
                        if(predicate_gpu){
                            const auto index=current!=&held?cursor-1:SIZE_MAX;
                            if(c.op=="DrawInstanced"sv || c.op=="DrawIndexedInstanced"sv || c.op=="Dispatch"sv || c.op=="DispatchMesh"sv){
                                const auto bound=bridge.pipelines.find(pipeline);const bool mesh=c.op=="DispatchMesh"sv,compute=c.op=="Dispatch"sv;
                                const bool indirect=compute || (mesh?device.mesh_support==NativeGraphics::MeshSupport::Indirect:
                                    bound==bridge.pipelines.end() || !bound->second.geometry || bound->second.geometry->stream_output.empty());
                                if(indirect)if(const auto [arguments,offset]=predicate_arguments(c,index);arguments){
                                    pending.push_front({compute?"DispatchIndirectGpu":mesh?"DispatchMeshIndirectGpu":c.op=="DrawInstanced"sv?"DrawIndirectGpu":"DrawIndexedIndirectGpu",{0,offset},{},{GraphicsView{arguments}}});continue;}
                                resolve_predicate();
                            }
                            else if(c.op=="CopyBufferRegion"sv){if(predicated_copy(v[0],v[1],v[2],v[3],v[4]))continue;resolve_predicate();}
                            else if(c.op=="CopyResource"sv){
                                const auto d=bridge.resources.find(v[0]),s=bridge.resources.find(v[1]);
                                if(d!=bridge.resources.end() && s!=bridge.resources.end() && predicated_copy(v[0],0,v[1],0,std::min(d->second.width,s->second.width)))continue;
                                resolve_predicate();
                            }
                            else if(c.op=="ClearUnorderedAccessViewUint"sv || c.op=="ClearUnorderedAccessViewFloat"sv){
                                auto view=c.views.at(0);view.resource=gpu_resource(v[2]);std::array<std::uint32_t,4> values;std::memcpy(values.data(),c.data.data(),16);
                                if(!static_cast<std::uint32_t>(v[4]) && native.graphics_predicated_clear_unordered(view,values,c.op.ends_with("Float"),predicate_gpu)){written.insert(v[2]);continue;}
                                resolve_predicate();
                            }
                            else if(c.op=="CopyTextureRegion"sv || c.op=="CopyTiles"sv || c.op=="ResolveSubresource"sv || c.op=="ResolveSubresourceRegion"sv ||
                                    c.op=="ClearDepthStencilView"sv || c.op=="ClearRenderTargetView"sv)resolve_predicate();
                        }
                        if(predicate_skip && (c.op=="DrawInstanced"sv || c.op=="DrawIndexedInstanced"sv || c.op=="Dispatch"sv || c.op=="DispatchMesh"sv ||
                            c.op=="CopyTextureRegion"sv || c.op=="CopyBufferRegion"sv || c.op=="CopyResource"sv || c.op=="CopyTiles"sv ||
                            c.op=="ResolveSubresource"sv || c.op=="ResolveSubresourceRegion"sv || c.op=="ClearDepthStencilView"sv || c.op=="ClearRenderTargetView"sv ||
                            c.op=="ClearUnorderedAccessViewUint"sv || c.op=="ClearUnorderedAccessViewFloat"sv || c.op=="ExecuteIndirect"sv))continue;
                        if(c.op=="CopyTiles"sv){
                            // 分塊資源與緩衝之間逐磚複製：每個磚在緩衝內占 64 KiB。緩衝分塊資源展開成連續範圍的 CopyBufferRegion；
                            // 貼圖的每個標準磚展開成 CopyTextureRegion（足跡列距＝一個磚寬的位元組數，邊緣磚裁到 mip 範圍）。
                            // 方向：旗標 2＝緩衝→分塊資源、4＝分塊資源→緩衝。packed mip 的緩衝版面未定義，這裡不支援並記錄。
                            const auto tiled_object=v[0],buffer_object=v[3],buffer_offset=v[4];const bool to_tiled=(v[5]&2)!=0;
                            const auto& tiled=bridge.resources.at(tiled_object);
                            if(!tiled.reserved || !(v[5]&6) || ((v[5]&6)==6)){report("List.CopyTiles：參數無效");continue;}
                            const auto layout=d3d12_tile_layout(tiled);std::vector<std::uint32_t> sequence;
                            if(!d3d12_region_tiles(layout,std::span(c.data).first(16),std::span(c.data).subspan(16,16),sequence)){report("List.CopyTiles：區域超出資源");continue;}
                            std::vector<D3D12State::Command> expanded;
                            if(tiled.dimension==1){
                                for(std::size_t i=0;i<sequence.size();){
                                    std::size_t run=1;while(i+run<sequence.size() && sequence[i+run]==sequence[i]+run)++run;
                                    const auto tiled_at=std::uint64_t{sequence[i]}*65536,linear_at=buffer_offset+std::uint64_t{i}*65536,size=std::min<std::uint64_t>(run*65536,tiled.width-std::min(tiled.width,tiled_at));
                                    if(size)expanded.push_back(to_tiled?D3D12State::Command{"CopyBufferRegion",{tiled_object,tiled_at,buffer_object,linear_at,size},{},{}}:
                                                                         D3D12State::Command{"CopyBufferRegion",{buffer_object,linear_at,tiled_object,tiled_at,size},{},{}});
                                    i+=run;
                                }
                            }else{
                                const auto shape=tiled.reserved->tiling.shape;const auto row=graphics_format_pitch(tiled.format,shape[0],shape[1])[0];bool packed=false;
                                for(std::size_t i=0;i<sequence.size();++i){
                                    const auto t=layout.tile(sequence[i]);if(t.packed){packed=true;continue;}
                                    const std::uint64_t width=std::max<std::uint64_t>(1,tiled.width>>t.level),height=std::max(1U,tiled.height>>t.level);
                                    const auto x0=t.x*shape[0],y0=t.y*shape[1];
                                    const auto w=static_cast<std::uint32_t>(std::min<std::uint64_t>(shape[0],width-x0)),h=static_cast<std::uint32_t>(std::min<std::uint64_t>(shape[1],height-y0));
                                    const auto subresource=t.layer*tiled.levels+t.level;
                                    // D3D12_TEXTURE_COPY_LOCATION：資源、型別（0 子資源、1 足跡）、子資源或足跡（位移、格式、寬、高、深、列距）。
                                    const auto location=[&](std::uint64_t resource,bool footprint){
                                        std::vector<std::uint8_t> l(48,0);std::memcpy(l.data(),&resource,8);const std::uint32_t type=footprint?1:0;std::memcpy(l.data()+8,&type,4);
                                        if(footprint){const std::uint64_t at=buffer_offset+std::uint64_t{i}*65536;const std::array<std::uint32_t,5> f{tiled.format,w,h,1,row};std::memcpy(l.data()+16,&at,8);std::memcpy(l.data()+24,f.data(),20);}
                                        else std::memcpy(l.data()+16,&subresource,4);
                                        return l;};
                                    D3D12State::Command copy{"CopyTextureRegion",{},{},{}};
                                    auto dst=location(to_tiled?tiled_object:buffer_object,!to_tiled),src=location(to_tiled?buffer_object:tiled_object,to_tiled);
                                    copy.data=std::move(dst);copy.data.insert(copy.data.end(),src.begin(),src.end());
                                    const std::array<std::uint32_t,6> box=to_tiled?std::array<std::uint32_t,6>{0,0,0,w,h,1}:std::array<std::uint32_t,6>{x0,y0,0,x0+w,y0+h,1};
                                    copy.data.resize(120);std::memcpy(copy.data.data()+96,box.data(),24);
                                    copy.values={0,to_tiled?x0:0,to_tiled?y0:0,0};
                                    expanded.push_back(std::move(copy));
                                }
                                if(packed)report("List.CopyTiles：packed mip");
                            }
                            for(auto i=expanded.rbegin();i!=expanded.rend();++i)pending.push_front(std::move(*i));
                            continue;
                        }
                        if(c.op=="BundleEnd"sv)in_bundle=false;
                        else if(c.op=="ExecuteBundle"sv){
                            const auto& bundle=bridge.lists.at(v[0]);
                            if(in_bundle || program->type!=0 || bundle.type!=1 || bundle.open || bundle.invalid_recording)throw std::invalid_argument("ExecuteBundle 目標無效");
                            pipeline=0;draw.topology=0;in_bundle=true;
                            pending.push_front({"BundleEnd",{},{},{}});
                            for(auto i=bundle.commands.rbegin();i!=bundle.commands.rend();++i)pending.push_front(*i);
                        }
                        else if(c.op=="SetPredication"sv){
                            predicate_skip=false;predicate_traced=false;predicate_gpu.reset();
                            if(v[0]){
                                // Operation 是 32 位元列舉：暫存器高 32 位元不保證為 0，只取低位。
                                const auto operation=static_cast<std::uint32_t>(v[2]);
                                if((v[1]&7) || operation>1 || program->type==1)throw std::invalid_argument("SetPredication 參數無效");
                                // 在 SetPredication 執行當下快照 64 位值，後續緩衝變動不改變判斷。來源在 GPU 時由 GPU 快照，後端不支援才同步讀回。
                                if(const auto& source=bridge.resources.at(v[0]);!source.cpu && source.gpu && source.dimension==1 && v[1]<=UINT32_MAX-8 && v[1]+8<=source.width){
                                    GraphicsResourceDesc d;d.dimension=1;d.width=16;d.bind=0x88;d.misc=0x10;d.initialized=d.width;auto snapshot=native.graphics_resource(d);
                                    if(native.graphics_predicate(gpu_resource(v[0]),static_cast<std::uint32_t>(v[1]),operation==0,snapshot))predicate_gpu=std::move(snapshot);
                                }
                                if(!predicate_gpu){
                                    const auto data=read_buffer(v[0],v[1],8);std::uint64_t value;std::memcpy(&value,data.data(),8);
                                    predicate_skip=operation==0?value==0:value!=0;
                                }
                                // 診斷（X64ARM_TRACE_GRAPHICS_STATS）：述詞來源、結果（GPU 判斷者未知）與範圍內受影響的命令種類。
                                predicate_traced=trace_stats_uploads;
                                if(trace_stats_uploads)++sync_reads[predicate_gpu?"predicate:gpu":predicate_skip?"predicate:cpu:skip":"predicate:cpu:run"];
                            }
                        }
                        else if(c.op=="ExecuteIndirect"sv){
                            const auto& signature=bridge.signatures.at(v[0]);
                            if(program->type!=0 && !(program->type==2 && signature.operation==2))throw std::invalid_argument("ExecuteIndirect 命令清單種類不符");
                            if(in_bundle && (v[4] || signature.arguments.size()!=1 || signature.operation==2))throw std::invalid_argument("Bundle 間接命令不允許修改繫結或使用計數緩衝");
                            const auto& active=signature.operation==2?compute_roots:graphics_roots;
                            if(signature.root && active.root!=signature.root)throw std::invalid_argument("ExecuteIndirect 根簽章不符");
                            if((v[3]&3) || (v[5]&3))throw std::invalid_argument("ExecuteIndirect 位移未對齊");
                            const auto& argument_resource=bridge.resources.at(v[2]);
                            if(argument_resource.dimension!=1 || v[3]>argument_resource.width || std::uint64_t{static_cast<std::uint32_t>(v[1])}*signature.stride>argument_resource.width-v[3])throw std::invalid_argument("ExecuteIndirect 最大命令範圍無效");
                            const auto& only=signature.arguments.front();const auto maximum=static_cast<std::uint32_t>(v[1]);
                            // DISPATCH_MESH（10）與 Dispatch 同為三個群組數，參數同樣可留在 GPU（Metal 間接 mesh 繪製的參數排列相同）。
                            // 診斷：X64ARM_D3D12_MESH_INDIRECT_READBACK=1 讓 DISPATCH_MESH 改走回讀展開（群組數經 CPU，可用 X64ARM_TRACE_MESH_DRAWS 看到）。
                            static const bool mesh_readback=[] {const auto* value=std::getenv("X64ARM_D3D12_MESH_INDIRECT_READBACK");return value && std::string_view(value)=="1";}();
                            const bool gpu_shape=signature.arguments.size()==1 && (only.type<=2 || (only.type==10 && !mesh_readback && device.mesh_support==NativeGraphics::MeshSupport::Indirect)) && !argument_resource.cpu &&
                               (only.type==2 || !bridge.pipelines.contains(pipeline) || !bridge.pipelines.at(pipeline).geometry ||
                                bridge.pipelines.at(pipeline).geometry->stream_output.empty()) &&
                               v[3]+std::uint64_t{maximum}*signature.stride<=UINT32_MAX;
                            const char* gpu_op=only.type==10?"DispatchMeshIndirectGpu":only.type==2?"DispatchIndirectGpu":only.type==1?"DrawIndexedIndirectGpu":"DrawIndirectGpu";
                            // 沒有幾何／曲面細分與遮蔽查詢的繪製：全部筆數合成一筆多記錄間接繪製，狀態只繫結一次（後端逐筆間接繪製）。
                            // X64ARM_D3D12_INDIRECT_MULTI=0 改回逐筆展開作對照。
                            static const bool indirect_multi=[] {const auto* text=std::getenv("X64ARM_D3D12_INDIRECT_MULTI");return !text || std::string_view(text)!="0";}();
                            const bool multi_draw=indirect_multi && only.type<=1 && maximum>1 && !occlusion_heap && [&]{
                                const auto state=bridge.pipelines.find(pipeline);return state!=bridge.pipelines.end() && !state->second.compute && !state->second.geometry && !state->second.hull && !state->second.domain;}();
                            // 診斷（X64ARM_D3D12_TRACE_INDIRECT_ARGS=1，預設關閉、會改變時序）：參數留在 GPU 的 Draw／DrawIndexed 型 ExecuteIndirect 在重播當下
                            // 同步讀回參數緩衝，列出實例數非零的筆數、實例總數、元素總數，以及可見筆數的 (索引數,起始索引,基底頂點) 集合雜湊（與順序無關）。
                            // 靜止場景中每幀數值若大幅變動，表示產生參數的 GPU 運算（剔除／壓實）結果不穩定；數值穩定而畫面仍變，問題在繪製端。
                            if(static const bool trace_args=[] {const auto* text=std::getenv("X64ARM_D3D12_TRACE_INDIRECT_ARGS");return text && std::string_view(text)=="1";}();
                               trace_args && gpu_shape && only.type<=1 && maximum){
                                const auto arg_words=only.type==1?5U:4U;const auto arg_data=read_buffer(v[2],v[3],std::uint64_t{maximum-1}*signature.stride+arg_words*4);
                                std::uint32_t arg_visible=0;std::uint64_t arg_instances=0,arg_elements=0,arg_set=0;
                                for(std::uint32_t i=0;i<maximum;++i){
                                    std::array<std::uint32_t,5> w{};std::memcpy(w.data(),arg_data.data()+std::size_t{i}*signature.stride,arg_words*4);
                                    if(!w[0] || !w[1])continue;
                                    ++arg_visible;arg_instances+=w[1];arg_elements+=std::uint64_t{w[0]}*w[1];
                                    std::uint64_t record_hash=UINT64_C(1469598103934665603);for(const auto x:{w[0],w[2],only.type==1?w[3]:0U}){record_hash=(record_hash^x)*UINT64_C(1099511628211);}arg_set+=record_hash*UINT64_C(0x9e3779b97f4a7c15);
                                }
                                std::fprintf(stderr,"[d3d12_ei_args] t=%.3f 型別=%u 參數=%llx+%llu 最大=%u 列距=%u 可見=%u 實例=%llu 元素=%llu 集合=%016llx\n",
                                    std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(),only.type,static_cast<unsigned long long>(v[2]),static_cast<unsigned long long>(v[3]),maximum,signature.stride,arg_visible,
                                    static_cast<unsigned long long>(arg_instances),static_cast<unsigned long long>(arg_elements),static_cast<unsigned long long>(arg_set));
                            }
                            // 診斷（X64ARM_TRACE_GRAPHICS_STATS）：參數留在 GPU 的 ExecuteIndirect 形狀（參數型別、有無計數緩衝、列距、最大筆數、是否合成多記錄）。
                            if(trace_stats_uploads && gpu_shape)++sync_reads["eig:"+std::to_string(only.type)+(v[4]?"/count":"/nocount")+"/stride"+std::to_string(signature.stride)+"/max"+std::to_string(maximum)+(multi_draw?"/multi":"")];
                            // GPU 述詞：參數在 GPU 且只有一個繪製／派送時把述詞當計數遮罩；其他形狀要在 CPU 展開，先取得述詞結果。
                            const auto record_words=only.type==2 || only.type==10?3U:only.type==1?5U:4U;const auto recorded_index=current!=&held?cursor-1:SIZE_MAX;
                            if(predicate_gpu && gpu_shape && !v[4] && maximum)if(const auto [arguments,offset]=predicate_arguments(c,recorded_index);arguments){
                                if(multi_draw)pending.push_front({gpu_op,{0,offset,maximum,record_words*4},{},{GraphicsView{arguments}}});
                                else for(auto i=maximum;i-->0;)pending.push_front({gpu_op,{0,offset+std::uint64_t{i}*record_words*4},{},{GraphicsView{arguments}}});
                                continue;
                            }
                            if(predicate_gpu && (!gpu_shape || !v[4])){resolve_predicate();if(predicate_skip)continue;}
                            if(gpu_shape && !v[4] && multi_draw){pending.push_front({gpu_op,{v[2],v[3],maximum,signature.stride},{},{}});continue;}
                            if(gpu_shape && !v[4]){
                                // 參數留在 GPU：簽章只有一個 Draw／DrawIndexed／Dispatch 且沒有計數緩衝時，D3D12 與 Metal 的間接參數排列相同，
                                // 直接展開成 GPU 間接命令，不必等前面的 GPU 工作完成再讀回（否則每次 ExecuteIndirect 都讓 CPU 與 GPU 互等）。
                                for(auto i=maximum;i-->0;)pending.push_front({gpu_op,{v[2],v[3]+std::uint64_t{i}*signature.stride},{},{}});
                                continue;
                            }
                            // 計數也在 GPU：先由 GPU 依計數遮罩參數到暫存緩衝（超出計數的筆數實例數／群組數歸零），再展開 maximum 筆 GPU 間接命令，
                            // 同樣不回讀。筆數上限內才採用，避免大量空命令；後端不支援的形狀退回回讀。X64ARM_D3D12_INDIRECT_COUNT_LIMIT=0 關閉。
                            static const std::uint32_t indirect_count_limit=[] {const auto* text=std::getenv("X64ARM_D3D12_INDIRECT_COUNT_LIMIT");
                                return text?static_cast<std::uint32_t>(std::min<unsigned long long>(std::strtoull(text,nullptr,10),65536ULL)):1024U;}();
                            if(gpu_shape && v[4] && maximum && maximum<=indirect_count_limit && v[5]<=UINT32_MAX-4 && !bridge.resources.at(v[4]).cpu){
                                const auto words=only.type==2 || only.type==10?3U:only.type==1?5U:4U;
                                // 同一 barrier 段落已在段落開頭一次遮罩（見 mask_groups）；否則單獨遮罩這一筆。
                                std::shared_ptr<GraphicsResource> scratch;std::uint32_t base=0;
                                if(current!=&held)if(const auto prepared=masked_indirect.find(cursor-1);prepared!=masked_indirect.end())scratch=prepared->second.first,base=prepared->second.second;
                                if(!scratch){
                                    GraphicsResourceDesc d;d.dimension=1;d.width=maximum*words*4;d.bind=0x88;d.misc=0x10;d.initialized=d.width;auto created=native.graphics_resource(d);
                                    const GraphicsIndirectCountMask job{gpu_resource(v[2]),static_cast<std::uint32_t>(v[3]),signature.stride,words,maximum,gpu_resource(v[4]),static_cast<std::uint32_t>(v[5]),0,only.type==2 || only.type==10};
                                    if(native.graphics_indirect_count_masks(std::span<const GraphicsIndirectCountMask>(&job,1),created))scratch=std::move(created);
                                }
                                if(scratch && predicate_gpu){
                                    if(auto [arguments,offset]=predicate_arguments(c,recorded_index,scratch,base);arguments)scratch=std::move(arguments),base=offset;
                                    else{resolve_predicate();if(predicate_skip)continue;}
                                }
                                if(scratch){
                                    // 診斷（預設關閉、會改變結果）：X64ARM_DEBUG_INDIRECT_COUNT_EXPAND=<N> 每次只展開前 N 筆，量測空命令的成本。
                                    static const std::uint32_t debug_expand=[] {const auto* text=std::getenv("X64ARM_DEBUG_INDIRECT_COUNT_EXPAND");return text?static_cast<std::uint32_t>(std::strtoul(text,nullptr,10)):0U;}();
                                    const auto records=debug_expand?std::min(maximum,debug_expand):maximum;
                                    if(multi_draw && records>1){pending.push_front({gpu_op,{0,base,records,words*4},{},{GraphicsView{scratch}}});continue;}
                                    for(auto i=records;i-->0;)pending.push_front({gpu_op,{0,base+std::uint64_t{i}*words*4},{},{GraphicsView{scratch}}});
                                    continue;
                                }
                            }
                            if(predicate_gpu){resolve_predicate();if(predicate_skip)continue;}
                            auto count=static_cast<std::uint32_t>(v[1]);
                            // 診斷（X64ARM_TRACE_GRAPHICS_STATS）：走回讀的簽章形狀（參數型別、計數緩衝、參數所在）與最大／實際筆數。
                            static const bool trace_indirect_shape=std::getenv("X64ARM_TRACE_GRAPHICS_STATS")!=nullptr;
                            std::string indirect_shape;
                            if(trace_indirect_shape){indirect_shape="ei:";for(const auto& a:signature.arguments)indirect_shape+=std::to_string(a.type)+".";
                                indirect_shape+=std::string(v[4]?"count":"nocount")+(argument_resource.cpu?"/cpu":"/gpu")+"/op"+std::to_string(signature.operation);++sync_reads[indirect_shape];sync_reads[indirect_shape+"/max"]+=static_cast<std::uint32_t>(v[1]);}
                            if(v[4]){const auto data=read_buffer(v[4],v[5],4);std::uint32_t limit;std::memcpy(&limit,data.data(),4);count=std::min(count,limit);}
                            if(trace_indirect_shape)sync_reads[indirect_shape+"/n"]+=count;
                            const auto data=read_buffer(v[2],v[3],std::uint64_t{count}*signature.stride);
                            if(trace_d3d12 && count && !signature.arguments.empty()){
                                // 只在同一參數位置的值改變時輸出，避免每幀重複的固定參數占滿上限。
                                static std::map<std::pair<std::uint64_t,std::uint64_t>,std::array<std::uint32_t,3>> last;watched_arguments().insert(v[2]);
                                const auto& a=signature.arguments.back();std::array<std::uint32_t,3> w{};std::memcpy(w.data(),data.data()+(signature.stride-a.size),std::min<std::size_t>(12,a.size));
                                const auto [seen,added]=last.try_emplace({v[2],v[3]},w);
                                if(added || seen->second!=w)seen->second=w,trace("[d3d12] ExecuteIndirect op=%u 參數=%llx+%llu 計數=%llx 筆數=%u/%u 末參數型別=%u 值=%u,%u,%u\n",signature.operation,
                                    static_cast<unsigned long long>(v[2]),static_cast<unsigned long long>(v[3]),static_cast<unsigned long long>(v[4]),count,static_cast<std::uint32_t>(v[1]),a.type,w[0],w[1],w[2]);
                            }
                            const bool compute_signature=signature.operation==2;
                            std::vector<D3D12State::Command> expanded;
                            const auto decode=[&](const D3D12State::IndirectArgument& a,const std::uint8_t* data,bool reset){
                                D3D12State::Command next;const auto word=[&](unsigned at){std::uint32_t n=0;if(!reset)std::memcpy(&n,data+at,4);return n;};
                                if(a.type<=2){if(reset)return;next.op=a.type==0?"DrawInstanced":a.type==1?"DrawIndexedInstanced":"Dispatch";for(unsigned at=0;at<a.size;at+=4)next.values.push_back(word(at));}
                                // DISPATCH_MESH（D3D12_DISPATCH_MESH_ARGUMENTS，三個群組數）：回讀後展開成 DispatchMesh。
                                else if(a.type==10){if(reset)return;next.op="DispatchMesh";for(unsigned at=0;at<12;at+=4)next.values.push_back(word(at));}
                                else if(a.type==3 || a.type==4){next.op=a.type==3?"IASetVertexBuffers":"IASetIndexBuffer";next.values={a.index,1,0};next.data.resize(16);if(!reset)std::memcpy(next.data.data(),data,16);}
                                else if(a.type==5){next.op=compute_signature?"SetComputeRoot32BitConstants"sv:"SetGraphicsRoot32BitConstants"sv;next.values={a.index,a.count,0,a.offset};next.data.resize(a.size);if(!reset)std::memcpy(next.data.data(),data,a.size);}
                                else{next.op=compute_signature?(a.type==6?"SetComputeRootConstantBufferView"sv:a.type==7?"SetComputeRootShaderResourceView"sv:"SetComputeRootUnorderedAccessView"sv):
                                    (a.type==6?"SetGraphicsRootConstantBufferView"sv:a.type==7?"SetGraphicsRootShaderResourceView"sv:"SetGraphicsRootUnorderedAccessView"sv);std::uint64_t address=0;if(!reset)std::memcpy(&address,data,8);next.values={a.index,address};}
                                expanded.push_back(std::move(next));
                            };
                            for(std::uint32_t i=0;i<count;++i){std::size_t offset=std::size_t{i}*signature.stride;for(const auto& a:signature.arguments){decode(a,data.data()+offset,false);offset+=a.size;}}
                            // 契約要求被簽章修改的 IA／根參數在呼叫後歸零，未涉及的狀態維持原值。
                            for(const auto& a:signature.arguments)decode(a,nullptr,true);
                            for(auto i=expanded.rbegin();i!=expanded.rend();++i)pending.push_front(std::move(*i));
                        }
                        else if(c.op=="SetPipelineState"sv)pipeline=v[0];
                        else if(ends("RootSignature"))roots.root=v[0];
                        else if(ends("RootDescriptorTable"))roots.table(static_cast<std::uint32_t>(v[0]),v[1]);
                        else if(ends("RootConstantBufferView") || ends("RootShaderResourceView") || ends("RootUnorderedAccessView"))roots.view(static_cast<std::uint32_t>(v[0]),v[1]);
                        else if(ends("Root32BitConstant")){const auto value=static_cast<std::uint32_t>(v[1]);roots.constant(static_cast<std::uint32_t>(v[0]),static_cast<std::uint32_t>(v[2])*4,{reinterpret_cast<const std::uint8_t*>(&value),4});}
                        else if(ends("Root32BitConstants"))roots.constant(static_cast<std::uint32_t>(v[0]),static_cast<std::uint32_t>(v[3])*4,d3d12_constant_data(c));
                        else if(c.op=="IASetPrimitiveTopology"sv)draw.topology=static_cast<std::uint32_t>(v[0]);
                        else if(c.op=="SOSetTargets"sv){
                            static_assert(sizeof(StreamBinding)==24);
                            if(!c.data.empty())std::memcpy(stream_bindings.data()+v[0],c.data.data(),c.data.size());
                        }
                        else if(c.op=="IASetVertexBuffers"sv){
                            const auto start_slot=static_cast<std::uint32_t>(v[0]); // 32 位元 StartSlot，忽略暫存器高位元。
                            const auto views=d3d12_input_views(c);
                            for(std::size_t i=0;i*16<views.size() && start_slot+i<draw.vertices.size();++i){
                                std::uint64_t location;std::uint32_t size,stride;std::memcpy(&location,views.data()+i*16,8);std::memcpy(&size,views.data()+i*16+8,4);std::memcpy(&stride,views.data()+i*16+12,4);
                                const auto [object,offset]=resource_at(location);
                                draw.vertices[start_slot+i]=object?GraphicsVertexBuffer{gpu_resource(object,offset,size,"vertex"),stride,static_cast<std::uint32_t>(offset)}:GraphicsVertexBuffer{};
                            }
                        }
                        else if(c.op=="IASetIndexBuffer"sv){
                            const auto view=d3d12_input_views(c);
                            if(view.size()<16){draw.indices.reset();continue;}
                            std::uint64_t location;std::uint32_t size,format;std::memcpy(&location,view.data(),8);std::memcpy(&size,view.data()+8,4);std::memcpy(&format,view.data()+12,4);
                            const auto [object,offset]=resource_at(location);draw.indices=object?gpu_resource(object,offset,size,"index"):nullptr;draw.index_offset=static_cast<std::uint32_t>(offset);draw.index_format=format;
                        }
                        else if(c.op=="RSSetViewports"sv){draw.viewports.clear();const auto items=d3d12_raster_data(c);for(std::size_t i=0;i+24<=items.size();i+=24){std::array<float,6> viewport;std::memcpy(viewport.data(),items.data()+i,24);draw.viewports.push_back(viewport);}
                            if(trace_frame_draws && !draw.viewports.empty() && draw.viewports[0][2]>=960.0F && draw.viewports[0][3]>=1.0F){
                                const auto packed=(static_cast<std::uint64_t>(draw.viewports[0][2])<<32)|static_cast<std::uint32_t>(draw.viewports[0][3]);
                                auto seen=frame_viewport.load(std::memory_order_relaxed);while(packed<seen && !frame_viewport.compare_exchange_weak(seen,packed,std::memory_order_relaxed)){}
                            }}
                        else if(c.op=="RSSetScissorRects"sv){draw.scissors.clear();const auto items=d3d12_raster_data(c);for(std::size_t i=0;i+16<=items.size();i+=16){std::array<std::int32_t,4> rect;std::memcpy(rect.data(),items.data()+i,16);draw.scissors.push_back(rect);}}
                        else if(c.op=="OMSetBlendFactor"sv)std::memcpy(draw.blend_factor.data(),c.data.data(),16);
                        else if(c.op=="OMSetStencilRef"sv)draw.stencil_reference=static_cast<std::uint32_t>(v[0]);
                        else if(c.op=="OMSetRenderTargets"sv){
                            target_count=c.data[0];for(auto& target:draw.targets)target={};
                            for(std::uint32_t i=0;i<target_count;++i)draw.targets[i]=c.views[i];
                            draw.depth=c.data[1]?c.views[target_count]:GraphicsView{};
                        }
                        else if(c.op=="ClearUnorderedAccessViewUint"sv || c.op=="ClearUnorderedAccessViewFloat"sv){
                            auto view=c.views.at(0);view.resource=gpu_resource(v[2]);std::array<std::uint32_t,4> values;std::memcpy(values.data(),c.data.data(),16);
                            if(watch(c.op,v[2]))trace("[d3d12] 監看 %s 資源=%llx first=%u count=%u format=%u flags=%u 值=%u 矩形=%llu\n",std::string(c.op).c_str(),static_cast<unsigned long long>(v[2]),view.first,view.count,view.format,view.flags,values[0],static_cast<unsigned long long>(v[4]));
                            const bool floating=c.op.ends_with("Float");const auto& desc=view.resource->desc;
                            if(D3D12Submitter::tracing() && d3d12_submitter_){
                                auto& stats=d3d12_submitter_->stats;stats.uav_clears.fetch_add(1,std::memory_order_relaxed);
                                std::uint64_t element=4;try{element=std::max(1U,graphics_format_bytes(view.format?view.format:desc.format));}catch(const std::invalid_argument&){}
                                stats.uav_clear_bytes.fetch_add(desc.dimension==1?view.count:std::uint64_t{std::max(1U,desc.width>>view.level)}*std::max(1U,desc.height>>view.level)*
                                    (desc.dimension==4?view.slices:std::max(1U,view.slices))*element,std::memory_order_relaxed);
                            }
                            // NumRects 是 32 位元參數：暫存器高位元可能殘留垃圾，誤判成有矩形會整個略過清除。
                            if(!static_cast<std::uint32_t>(v[4])){
                                if(!native.graphics_clear_unordered(view,values,floating))throw std::invalid_argument("UAV 清除值與格式不相容");
                            }else{
                                // 共用 Metal 清除與複製：矩形只影響指定區域，其餘像素保持原值。
                                GraphicsView cleared=view;
                                if(desc.dimension!=1){cleared.resource=native.graphics_resource(desc);if(!native.graphics_clear_unordered(cleared,values,floating))throw std::invalid_argument("UAV 清除格式不相容");}
                                const auto element=std::max(1U,graphics_format_bytes(view.format?view.format:desc.format));
                                const auto width=desc.dimension==1?view.count/element:std::max(1U,desc.width>>view.level),height=desc.dimension==1?1U:std::max(1U,desc.height>>view.level);
                                for(std::size_t at=16;at<c.data.size();at+=16){
                                    std::array<std::int32_t,4> rect;std::memcpy(rect.data(),c.data.data()+at,16);
                                    const auto x=static_cast<std::uint32_t>(std::clamp<std::int64_t>(rect[0],0,width)),y=static_cast<std::uint32_t>(std::clamp<std::int64_t>(rect[1],0,height));
                                    const auto right=static_cast<std::uint32_t>(std::clamp<std::int64_t>(rect[2],0,width)),bottom=static_cast<std::uint32_t>(std::clamp<std::int64_t>(rect[3],0,height));
                                    if(right<=x || bottom<=y)continue;
                                    if(desc.dimension==1){auto region=view;region.first+=x*element;region.count=(right-x)*element;if(!native.graphics_clear_unordered(region,values,floating))throw std::invalid_argument("UAV 清除格式不相容");}
                                    else if(desc.dimension==4)native.graphics_copy(view,cleared,{x,y,view.slice},{x,y,view.slice,right,bottom,view.slice+view.slices});
                                    else for(std::uint32_t slice=0;slice<view.slices;++slice){auto to=view,from=cleared;to.slice+=slice;from.slice+=slice;native.graphics_copy(to,from,{x,y,0},{x,y,0,right,bottom,1});}
                                }
                            }
                            written.insert(v[2]);
                        }
                        else if(c.op=="ResolveSubresource"sv){
                            // (目的, 目的子資源, 來源, 來源子資源, 格式)：多重取樣來源解析到單一取樣目的；子資源＝層級＋切片×層級數。
                            const auto view=[&](std::uint64_t object,std::uint64_t subresource){
                                GraphicsView out;out.resource=gpu_resource(object);if(!out.resource)throw std::invalid_argument("ResolveSubresource 資源無效");
                                const auto levels=std::max<std::uint32_t>(out.resource->desc.levels,1);const auto index=static_cast<std::uint32_t>(subresource);
                                out.level=index%levels;out.slice=index/levels;out.format=static_cast<std::uint32_t>(v[4]);return out;};
                            native.graphics_resolve(view(v[0],v[1]),view(v[2],v[3]),static_cast<std::uint32_t>(v[4]));written.insert(v[0]);
                        }
                        else if(c.op=="ResolveSubresourceRegion"sv){
                            // (目的, 目的子資源, X, Y, 來源, 來源子資源, 來源矩形, 格式, 模式)。單一取樣來源等同複製；多重取樣色彩以平均解析，
                            // 只取部分範圍時先解析到暫時貼圖再複製該範圍。深度與最小／最大值解析沒有對應的後端路徑。
                            const auto view=[&](std::uint64_t object,std::uint64_t subresource){
                                GraphicsView out;out.resource=gpu_resource(object);if(!out.resource)throw std::invalid_argument("ResolveSubresourceRegion 資源無效");
                                const auto levels=std::max<std::uint32_t>(out.resource->desc.levels,1);const auto index=static_cast<std::uint32_t>(subresource);
                                out.level=index%levels;out.slice=index/levels;out.format=static_cast<std::uint32_t>(v[7]);return out;};
                            const auto target=view(v[0],v[1]),source=view(v[4],v[5]);const auto& from=source.resource->desc;const auto& to=target.resource->desc;
                            const auto width=std::max(1U,from.width>>source.level),height=std::max(1U,from.height>>source.level);
                            const auto to_width=std::max(1U,to.width>>target.level),to_height=std::max(1U,to.height>>target.level);
                            const auto x=static_cast<std::uint32_t>(v[2]),y=static_cast<std::uint32_t>(v[3]);
                            std::array<std::int32_t,4> rect{0,0,static_cast<std::int32_t>(width),static_cast<std::int32_t>(height)};
                            if(c.data.size()>=16)std::memcpy(rect.data(),c.data.data(),16);
                            if(rect[0]<0 || rect[1]<0 || rect[0]>=rect[2] || rect[1]>=rect[3] || static_cast<std::uint32_t>(rect[2])>width || static_cast<std::uint32_t>(rect[3])>height ||
                               x>to_width || y>to_height || static_cast<std::uint32_t>(rect[2]-rect[0])>to_width-x || static_cast<std::uint32_t>(rect[3]-rect[1])>to_height-y){
                                report("List.ResolveSubresourceRegion：範圍無效");continue;}
                            const std::array<std::uint32_t,6> box{static_cast<std::uint32_t>(rect[0]),static_cast<std::uint32_t>(rect[1]),0,static_cast<std::uint32_t>(rect[2]),static_cast<std::uint32_t>(rect[3]),1};
                            if(from.samples<=1)native.graphics_copy(target,source,{x,y,0},box);
                            else if(v[8]!=3){report("List.ResolveSubresourceRegion：模式 "+std::to_string(v[8]));continue;}
                            else if(!x && !y && !box[0] && !box[1] && box[3]==width && box[4]==height && to_width==width && to_height==height)
                                native.graphics_resolve(target,source,static_cast<std::uint32_t>(v[7]));
                            else{
                                GraphicsResourceDesc d;d.dimension=3;d.width=width;d.height=height;d.format=static_cast<std::uint32_t>(v[7]);d.bind=0x28U;
                                GraphicsView whole;whole.resource=native.graphics_resource(d);whole.format=d.format;
                                native.graphics_resolve(whole,source,d.format);native.graphics_copy(target,whole,{x,y,0},box);
                            }
                            written.insert(v[0]);
                        }
                        else if(c.op=="ClearRenderTargetView"sv){std::array<float,4> color;std::memcpy(color.data(),c.data.data(),16);clear_view(c.views[0],color,0,std::span(c.data).subspan(16));}
                        else if(c.op=="ClearDepthStencilView"sv){
                            float depth;std::memcpy(&depth,c.data.data(),4);const std::array<float,4> values{depth,static_cast<float>(v[3]&0xffU),0,0};
                            if(v[1]&3)clear_view(c.views[0],values,static_cast<std::uint32_t>(v[1])&3U,std::span(c.data).subspan(4));
                        }
                        else if(c.op=="DrawInstanced"sv || c.op=="DrawIndexedInstanced"sv || c.op=="DrawIndirectGpu"sv || c.op=="DrawIndexedIndirectGpu"sv || c.op=="DispatchMesh"sv ||
                                c.op=="DispatchMeshIndirectGpu"sv){
                            const auto p=bridge.pipelines.find(pipeline);if(p==bridge.pipelines.end() || p->second.compute)throw std::invalid_argument("Draw 缺少繪圖管線");
                            // DispatchMesh 需要 mesh 管線，一般繪製需要頂點著色器管線（D3D12 規則）。
                            const bool mesh_dispatch=c.op.starts_with("DispatchMesh");
                            if(mesh_dispatch!=static_cast<bool>(p->second.mesh))throw std::invalid_argument(mesh_dispatch?"DispatchMesh 缺少 mesh 管線":"Draw 用了 mesh 管線");
                            if(pass_active){
                                const auto& next=draw.targets[0];
                                if(next.resource!=pass_target.resource || next.slice!=pass_target.slice || next.level!=pass_target.level){
                                    if(pass_draws)pass_dump(pass_target,"after");
                                    pass_target=next;pass_draws=0;pass_dump(pass_target,"before");
                                }
                                ++pass_draws;pass_pipeline=pipeline;
                                const auto& vertex=p->second.shader?p->second.shader:p->second.mesh;pass_vs=vertex?vertex->debug_key:0;pass_ps=p->second.pixel?p->second.pixel->debug_key:0;
                            }
                            const bool timing=D3D12Submitter::tracing() && d3d12_submitter_;const auto t0=timing?D3D12Submitter::now_ns():0;
                            const auto& signature=signature_of(graphics_roots);auto& d=draw;
                            // 管線沒有用到的階段清空；用到的階段由 bind 決定沿用或重做。
                            const std::array<bool,6> used_stages{true,static_cast<bool>(p->second.pixel),static_cast<bool>(p->second.geometry),static_cast<bool>(p->second.hull),static_cast<bool>(p->second.domain),mesh_dispatch && p->second.amplification};
                            for(unsigned i=0;i<draw_extents.size();++i)if(!used_stages[i]){if(d.stages.part(i))clear_stage(d.stages.edit(i),draw_extents[i]);draw_bindings[i]={};}
                            if(p->second.geometry && !p->second.geometry->stream_output.empty())++bind_epoch; // 串流輸出會改變保留緩衝的別名
                            // D3D12_SHADER_VISIBILITY：VS＝1、AMPLIFICATION＝6、MESH＝7。mesh 管線的 MS 放在 stages[0]、AS 放在 stages[5]。
                            if(mesh_dispatch){
                                bind(d.stages.edit(0),p->second.mesh,graphics_roots,signature,7,p->second,0);
                                if(p->second.amplification){bind(d.stages.edit(5),p->second.amplification,graphics_roots,signature,6,p->second,5);}
                            }else{bind(d.stages.edit(0),p->second.shader,graphics_roots,signature,1,p->second,0);}
                            d.mesh=mesh_dispatch;d.mesh_groups={};
                            // 診斷：X64ARM_TRACE_D3D12_MESH_INPUTS=1 每 20 秒對 12 次 mesh 繪製列出 MS 階段各 SRV 繫結（格式、first、count、stride、資源大小）
                            // 與資源開頭 32 位元組、first 處 32 位元組（以 4 位元組元素換算），以及 cb0 第 24～25 列。讀回會同步 GPU，只供查資料用。
                            bool mesh_traced=false;
                            if(static const bool trace_inputs=std::getenv("X64ARM_TRACE_D3D12_MESH_INPUTS")!=nullptr;trace_inputs && mesh_dispatch){
                                static std::chrono::steady_clock::time_point batch{};static unsigned left=0;
                                const auto now=std::chrono::steady_clock::now();
                                if(!left && now-batch>std::chrono::seconds(20)){batch=now;left=12;}
                                if(left){
                                    --left;mesh_traced=true;
                                    const auto hex=[&](const std::shared_ptr<GraphicsResource>& resource,std::uint64_t offset,std::uint32_t bytes){
                                        std::string text;if(!resource || offset>=resource->desc.width)return text;
                                        try{GraphicsView range{resource};range.first=static_cast<std::uint32_t>(offset);range.count=static_cast<std::uint32_t>(std::min<std::uint64_t>(bytes,resource->desc.width-offset));
                                            const auto data=native.graphics_read(range);char cell[12];
                                            for(std::size_t i=0;i+4<=data.size() && i<bytes;i+=4){std::uint32_t word=0;std::memcpy(&word,data.data()+i,4);std::snprintf(cell,sizeof cell,"%08x ",word);text+=cell;}
                                        }catch(const std::exception& error){text=std::string("讀回失敗：")+error.what();}
                                        return text;
                                    };
                                    std::fprintf(stderr,"[d3d12_mesh_inputs] pipeline=%llu op=%.*s values=%llu,%llu,%llu\n",static_cast<unsigned long long>(p->second.serial),static_cast<int>(c.op.size()),c.op.data(),
                                        static_cast<unsigned long long>(v.size()>0?v[0]:0),static_cast<unsigned long long>(v.size()>1?v[1]:0),static_cast<unsigned long long>(v.size()>2?v[2]:0));
                                    const auto& stage=d.stages[0];
                                    for(unsigned i=0;i<32;++i){const auto& view=stage.resources[i];if(!view.resource)continue;
                                        std::fprintf(stderr,"[d3d12_mesh_inputs]  t%u format=%u first=%u count=%u stride=%u flags=%#x width=%llu head=%s| at_first=%s\n",i,view.format,view.first,view.count,view.stride,view.flags,
                                            static_cast<unsigned long long>(view.resource->desc.width),hex(view.resource,0,32).c_str(),hex(view.resource,view.first,48).c_str());}
                                    // 描述元表：類型、space／slot、鏡像位移與前 6 個表項（各 16 位元組：兩個 64 位元字組）。
                                    for(const auto& table:stage.tables){
                                        std::string entries;
                                        if(table.heap){try{GraphicsView range{table.heap};range.first=static_cast<std::uint32_t>(table.offset);
                                            range.count=static_cast<std::uint32_t>(std::min<std::uint64_t>(96,table.heap->desc.width>table.offset?table.heap->desc.width-table.offset:0));
                                            const auto data=native.graphics_read(range);char cell[40];
                                            for(std::size_t at=0;at+16<=data.size();at+=16){std::uint64_t low=0,high=0;std::memcpy(&low,data.data()+at,8);std::memcpy(&high,data.data()+at+8,8);
                                                std::snprintf(cell,sizeof cell,"[%llx,%llx] ",static_cast<unsigned long long>(low),static_cast<unsigned long long>(high));entries+=cell;}
                                        }catch(const std::exception& error){entries=error.what();}}
                                        std::fprintf(stderr,"[d3d12_mesh_inputs]  table type=%u space=%u slot=%u offset=%llu heap_width=%u views=%zu entries=%s\n",static_cast<unsigned>(table.type),table.space,table.slot,
                                            static_cast<unsigned long long>(table.offset),table.heap?table.heap->desc.width:0U,table.views.size(),entries.c_str());
                                    }
                                    for(unsigned i=0;i<2;++i)if(stage.constants[i])
                                        std::fprintf(stderr,"[d3d12_mesh_inputs]  cb%u offset=%u width=%llu rows24_25=%s\n",i,stage.constant_offsets[i],static_cast<unsigned long long>(stage.constants[i]->desc.width),
                                            hex(stage.constants[i],std::uint64_t{stage.constant_offsets[i]}+24U*16U,32).c_str());
                                }
                            }
                            const auto t1=timing?D3D12Submitter::now_ns():0;
                            if(p->second.pixel){bind(d.stages.edit(1),p->second.pixel,graphics_roots,signature,5,p->second,1);}
                            // D3D12_SHADER_VISIBILITY：GS＝4、HS＝2、DS＝3。
                            if(p->second.geometry){bind(d.stages.edit(2),p->second.geometry,graphics_roots,signature,4,p->second,2);}
                            if(p->second.hull){bind(d.stages.edit(3),p->second.hull,graphics_roots,signature,2,p->second,3);}
                            if(p->second.domain){bind(d.stages.edit(4),p->second.domain,graphics_roots,signature,3,p->second,4);}
                            const auto t2=timing?D3D12Submitter::now_ns():0;
                            if(draw_pipeline!=pipeline){d.layout=p->second.layout;d.blend=p->second.blend;d.depth_state=p->second.depth;d.raster=p->second.raster;d.sample_mask=p->second.sample_mask;d.pipeline_serial=p->second.serial;draw_pipeline=pipeline;}
                            d.indirect.reset();d.indirect_offset=0;d.indirect_count=1;d.indirect_stride=0;d.count=0;d.instances=1;d.start=0;d.base_vertex=0;d.start_instance=0;d.visibility.reset();d.visibility_offset=0;
                            const bool indexed=c.op=="DrawIndexedInstanced"sv || c.op=="DrawIndexedIndirectGpu"sv;d.indexed=indexed;
                            if(c.op.ends_with("IndirectGpu")){d.indirect=!c.views.empty() && c.views[0].resource?c.views[0].resource:gpu_resource(v[0]);d.indirect_offset=static_cast<std::uint32_t>(v[1]);
                                if(v.size()>=4){d.indirect_count=static_cast<std::uint32_t>(v[2]);d.indirect_stride=static_cast<std::uint32_t>(v[3]);}}
                            else if(mesh_dispatch){
                                // DispatchMesh(X, Y, Z)（間接版本的群組數在 d.indirect）：有 AS 時是 object 群組數，否則是 mesh 群組數；任一維為 0 時不繪製。
                                d.mesh_groups={static_cast<std::uint32_t>(v[0]),static_cast<std::uint32_t>(v[1]),static_cast<std::uint32_t>(v[2])};
                            }
                            else {
                                d.count=static_cast<std::uint32_t>(v[0]);d.instances=static_cast<std::uint32_t>(v[1]);d.start=static_cast<std::uint32_t>(v[2]);
                                if(indexed){d.base_vertex=static_cast<std::int32_t>(static_cast<std::uint32_t>(v[3]));d.start_instance=static_cast<std::uint32_t>(v[4]);}else d.start_instance=static_cast<std::uint32_t>(v[3]);
                            }
                            if(occlusion_heap){
                                auto& occlusion=bridge.query_heaps.at(occlusion_heap).occlusion[occlusion_index];
                                if(occlusion.first+occlusion.slots>=occlusion_arena_slots)throw std::invalid_argument("單一遮蔽查詢內的繪製次數超過上限");
                                d.visibility=occlusion.buffer;d.visibility_offset=(occlusion.first+occlusion.slots++)*8;
                                if(bridge.occlusion_arena.buffer==occlusion.buffer)bridge.occlusion_arena.used=std::max(bridge.occlusion_arena.used,occlusion.first+occlusion.slots);
                            }
                            if(timing)d3d12_submitter_->stats.draws.fetch_add(1,std::memory_order_relaxed);
                            // 診斷（關鍵路徑敏感度）：X64ARM_DEBUG_FRONTEND_DELAY_NS=<奈秒> 每次繪製在前端忙等，看 fps 對前端成本的敏感程度。
                            if(static const auto delay=[] {const auto* text=std::getenv("X64ARM_DEBUG_FRONTEND_DELAY_NS");return text?std::strtoull(text,nullptr,10):0ULL;}();delay){
                                const auto until=std::chrono::steady_clock::now()+std::chrono::nanoseconds(delay);while(std::chrono::steady_clock::now()<until){}
                            }
                            const auto t3=timing?D3D12Submitter::now_ns():0;std::uint64_t t4=t3;
                            const auto pool_wait=device.pool?device.pool->wait_ns:0;
                            // 同一診斷：X64ARM_TRACE_D3D12_PASS_SRVS=<著色器鍵,…> 時，命中的繪製把 VS／PS 綁定的 SRV 與前兩個常數緩衝讀回。
                            if(pass_active && pass_ps)pass_inputs(d.stages[0],0,pass_ps);
                            if(pass_active && pass_ps)pass_inputs(d.stages[1],1,pass_ps);
                            if(p->second.geometry && !p->second.geometry->stream_output.empty()){
                                // 獨立的 SO 視圖保留起始位移、容量、間隙與尾端資料；計數器在重播時讀寫。
                                struct Output {GraphicsView target,counter;std::uint32_t begin{},filled{};};
                                std::array<Output,4> outputs{};
                                for(unsigned i=0;i<outputs.size();++i){
                                    const auto& b=stream_bindings[i];if(!b.size)continue;
                                    const auto [id,offset]=resource_at(b.address);
                                    const auto [counter_id,counter_offset]=resource_at(b.counter);
                                    if(!id || !counter_id || (b.counter&3) || b.size>bridge.resources.at(id).width-offset ||
                                       bridge.resources.at(counter_id).width-counter_offset<4)throw std::invalid_argument("SO 緩衝視圖越界");
                                    auto& out=outputs[i];out.target.resource=gpu_resource(id,offset,b.size,"SO");
                                    out.begin=static_cast<std::uint32_t>(offset);
                                    out.counter.resource=gpu_resource(counter_id,counter_offset,4,"SO counter");
                                    out.counter.first=static_cast<std::uint32_t>(counter_offset);out.counter.count=4;
                                    const auto count=native.graphics_read(out.counter);
                                    if(count.size()!=4)throw std::runtime_error("SO 計數器讀取失敗");
                                    std::memcpy(&out.filled,count.data(),4);
                                    GraphicsResourceDesc desc;desc.width=static_cast<std::uint32_t>(b.size);desc.bind=0x10;
                                    auto target=native.graphics_resource(desc);target->stream_cursor=out.filled;
                                    if(out.filled<b.size)native.graphics_copy(GraphicsView{target},out.target,{out.filled,0,0},
                                        {out.begin+out.filled,0,0,out.begin+desc.width,1,1});
                                    d.stream_targets[i]=std::move(target);
                                    written.insert(id);written.insert(counter_id);
                                }
                                native.graphics_draw(d);native.graphics_sync();
                                for(unsigned i=0;i<outputs.size();++i){
                                    auto target=std::move(d.stream_targets[i]);if(!target)continue;
                                    const auto& out=outputs[i];const auto end=static_cast<std::uint32_t>(target->stream_cursor);
                                    if(end<=out.filled)continue;
                                    native.graphics_copy(out.target,GraphicsView{target},{out.begin+out.filled,0,0},{out.filled,0,0,end,1,1});
                                    native.graphics_write(out.counter,{reinterpret_cast<const std::uint8_t*>(&end),4},4,4);
                                }
                            }else if(mesh_traced){
                                // 同一診斷：繪製前後各讀回深度與第一個色彩目標，列出大小與變動的位元組數——分辨 mesh 幾何有沒有光柵化。
                                const auto snapshot=[&](const GraphicsView& view){std::vector<std::uint8_t> data;if(view.resource){try{data=native.graphics_read(view);}catch(const std::exception&){}}return data;};
                                const auto depth_before=snapshot(d.depth),color_before=snapshot(d.targets[0]);
                                if(d.indirect){
                                    d3d12_traced_mesh_indirect().store(d.indirect.get(),std::memory_order_relaxed);
                                    std::string words;
                                    try{GraphicsView range{d.indirect};range.first=d.indirect_offset;range.count=static_cast<std::uint32_t>(std::min<std::uint64_t>(16,d.indirect->desc.width-std::min<std::uint64_t>(d.indirect_offset,d.indirect->desc.width)));
                                        const auto data=native.graphics_read(range);char cell[12];
                                        for(std::size_t i=0;i+4<=data.size();i+=4){std::uint32_t word=0;std::memcpy(&word,data.data()+i,4);std::snprintf(cell,sizeof cell,"%u ",word);words+=cell;}
                                    }catch(const std::exception& error){words=error.what();}
                                    std::fprintf(stderr,"[d3d12_mesh_inputs]  indirect width=%llu offset=%u count=%u stride=%u args=%s\n",static_cast<unsigned long long>(d.indirect->desc.width),d.indirect_offset,d.indirect_count,d.indirect_stride,words.c_str());
                                }else std::fprintf(stderr,"[d3d12_mesh_inputs]  direct groups=%u,%u,%u\n",d.mesh_groups[0],d.mesh_groups[1],d.mesh_groups[2]);
                                native.graphics_draw(d);native.graphics_sync();
                                const auto depth_after=snapshot(d.depth),color_after=snapshot(d.targets[0]);
                                const auto changed=[](const std::vector<std::uint8_t>& a,const std::vector<std::uint8_t>& b){std::size_t n=0;for(std::size_t i=0;i<std::min(a.size(),b.size());++i)n+=a[i]!=b[i];return n;};
                                std::fprintf(stderr,"[d3d12_mesh_inputs]  targets depth=%ux%u fmt=%u bytes=%zu changed=%zu color0=%ux%u fmt=%u bytes=%zu changed=%zu raster_bytes=%zu depth_state_bytes=%zu\n",
                                    d.depth.resource?d.depth.resource->desc.width:0,d.depth.resource?d.depth.resource->desc.height:0,d.depth.format,depth_after.size(),changed(depth_before,depth_after),
                                    d.targets[0].resource?d.targets[0].resource->desc.width:0,d.targets[0].resource?d.targets[0].resource->desc.height:0,d.targets[0].format,color_after.size(),changed(color_before,color_after),
                                    d.raster.size(),d.depth_state.size());
                                {std::string depth_hex,raster_hex;char cell[4];
                                 for(const auto byte:d.depth_state){std::snprintf(cell,sizeof cell,"%02x",static_cast<unsigned>(byte));depth_hex+=cell;}
                                 for(const auto byte:d.raster){std::snprintf(cell,sizeof cell,"%02x",static_cast<unsigned>(byte));raster_hex+=cell;}
                                 std::fprintf(stderr,"[d3d12_mesh_inputs]  state ps=%d mesh_info=%u,%u depth_state=%s raster=%s\n",p->second.pixel?1:0,
                                    d.stages[0].shader?0U:0U,0U,depth_hex.c_str(),raster_hex.c_str());}
                            }else{
                                const auto discard_view=[&](GraphicsView& view,bool set){
                                    if(!view.resource)return;
                                    if(!set)view.flags&=~graphics_view_discarded;
                                    else if(std::erase(discarded,view.resource.get()))view.flags|=graphics_view_discarded;};
                                const bool loads=!discarded.empty();
                                if(loads){for(auto& view:d.targets)discard_view(view,true);discard_view(d.depth,true);}
                                if(device.pool){auto& slot=device.pool->fill(native,d);if(timing)t4=D3D12Submitter::now_ns();native.graphics_draw_retained(slot.draw);slot.ticket=native.graphics_ticket();}
                                else native.graphics_draw(d);
                                if(loads){for(auto& view:d.targets)discard_view(view,false);discard_view(d.depth,false);}
                            }
                            // 診斷：逐 pass 傾印的那一幀，每次繪製列出狀態（seq 是所屬段落「after」的序號）：目標數、深度目標、數量、
                            // 視埠、剪裁與混色／深度模板／光柵狀態的原始位元組，用來分辨沒有寫出像素的繪製是被哪個狀態擋下。
                            if(pass_active){
                                const auto hex_bytes=[](const std::vector<std::uint8_t>& data,std::size_t limit){std::string out;char cell[4];
                                    for(std::size_t i=0;i<data.size() && i<limit;++i){std::snprintf(cell,sizeof cell,"%02x",static_cast<unsigned>(data[i]));out+=cell;}return out;};
                                unsigned bound_targets=0;for(const auto& bound:d.targets)bound_targets+=bound.resource?1U:0U;
                                const std::array<float,6> no_viewport{};const std::array<std::int32_t,4> no_scissor{};
                                const auto& viewport=d.viewports.empty()?no_viewport:d.viewports[0];const auto& scissor=d.scissors.empty()?no_scissor:d.scissors[0];
                                std::fprintf(stderr,"[d3d12_pass_draw] seq=%u op=%.*s vs=%016llx ps=%016llx targets=%u depth=%p:f%u count=%u instances=%u indirect=%d mask=%#x stencil_ref=%u "
                                    "viewport=%g,%g,%g,%g,%g,%g scissor=%d,%d,%d,%d blend=%s depth_state=%s raster=%s\n",d3d12_pass_stats().sequence.load(std::memory_order_relaxed),
                                    static_cast<int>(c.op.size()),c.op.data(),static_cast<unsigned long long>(pass_vs),static_cast<unsigned long long>(pass_ps),bound_targets,
                                    static_cast<const void*>(d.depth.resource.get()),d.depth.format,d.count,d.instances,d.indirect?1:0,d.sample_mask,d.stencil_reference,
                                    viewport[0],viewport[1],viewport[2],viewport[3],viewport[4],viewport[5],scissor[0],scissor[1],scissor[2],scissor[3],
                                    hex_bytes(d.blend,48).c_str(),hex_bytes(d.depth_state,64).c_str(),hex_bytes(d.raster,48).c_str());
                                // 同一繪製的幾何與常數來源（後端資源指標＋位移）：同一鏡頭的兩幀逐筆比對，分辨變動來自輸入位置或 GPU 端內容。
                                {
                                    std::string inputs;char cell[96];
                                    std::snprintf(cell,sizeof cell,"start=%u base=%d first_instance=%u indexed=%d ib=%p+%u",d.start,d.base_vertex,d.start_instance,d.indexed?1:0,static_cast<const void*>(d.indices.get()),d.index_offset);inputs+=cell;
                                    for(unsigned slot=0;slot<4;++slot)if(d.vertices[slot].resource){std::snprintf(cell,sizeof cell," vb%u=%p+%u/%u",slot,static_cast<const void*>(d.vertices[slot].resource.get()),d.vertices[slot].offset,d.vertices[slot].stride);inputs+=cell;}
                                    for(unsigned stage=0;stage<2;++stage)for(unsigned slot=0;slot<15;++slot)if(d.stages[stage].constants[slot]){
                                        std::snprintf(cell,sizeof cell," %s%u=%p+%u",stage?"pcb":"vcb",slot,static_cast<const void*>(d.stages[stage].constants[slot].get()),d.stages[stage].constant_offsets[slot]);inputs+=cell;}
                                    std::snprintf(cell,sizeof cell," vtables=%zu ptables=%zu",d.stages[0].tables.size(),d.stages[1].tables.size());inputs+=cell;
                                    std::fprintf(stderr,"[d3d12_pass_in] seq=%u %s\n",d3d12_pass_stats().sequence.load(std::memory_order_relaxed),inputs.c_str());
                                }
                                // 頂點數很少的非索引繪製（全螢幕三角形等）另列第 0 槽頂點緩衝的繫結與開頭內容：分辨「緩衝沒繫結」與「內容沒到 GPU」。
                                if(!d.indexed && !d.indirect && d.count<=6){
                                    const auto& stream=d.vertices[0];std::string content;
                                    if(stream.resource)try{
                                        GraphicsView range{stream.resource};range.first=stream.offset;
                                        const auto total=stream.resource->desc.width;const auto wanted=std::uint64_t{stream.stride?stream.stride:16U}*std::max<std::uint32_t>(d.count,1);
                                        range.count=static_cast<std::uint32_t>(std::min<std::uint64_t>({wanted,UINT64_C(144),total>stream.offset?total-stream.offset:0}));
                                        const auto data=native.graphics_read(range);char cell[24];
                                        for(std::size_t i=0;i+4<=data.size();i+=4){float value;std::memcpy(&value,data.data()+i,4);std::snprintf(cell,sizeof cell,"%g ",value);content+=cell;}
                                    }catch(const std::exception& error){content=std::string("讀回失敗：")+error.what();}
                                    std::fprintf(stderr,"[d3d12_pass_vb] seq=%u vs=%016llx vb0=%p width=%llu offset=%u stride=%u layout=%zu start=%u data=%s\n",d3d12_pass_stats().sequence.load(std::memory_order_relaxed),
                                        static_cast<unsigned long long>(pass_vs),static_cast<const void*>(stream.resource.get()),
                                        static_cast<unsigned long long>(stream.resource?stream.resource->desc.width:0),stream.offset,stream.stride,d.layout.size(),d.start,content.c_str());
                                }
                            }
                            if(timing){
                                auto& stats=d3d12_submitter_->stats;const auto t5=D3D12Submitter::now_ns();
                                stats.draw_vs.fetch_add(t1-t0,std::memory_order_relaxed);stats.draw_ps.fetch_add(t2-t1,std::memory_order_relaxed);stats.draw_setup.fetch_add(t3-t2,std::memory_order_relaxed);
                                const auto waited=device.pool?device.pool->wait_ns-pool_wait:0;
                                stats.draw_fill.fetch_add(t4-t3-std::min(waited,t4-t3),std::memory_order_relaxed);stats.draw_fill_wait.fetch_add(waited,std::memory_order_relaxed);stats.draw_post.fetch_add(t5-t4,std::memory_order_relaxed);
                            }
                        }
                        else if(c.op=="BeginQuery"sv || c.op=="EndQuery"sv){
                            const auto heap=bridge.query_heaps.find(v[0]);const auto type=static_cast<std::uint32_t>(v[1]),index=static_cast<std::uint32_t>(v[2]);
                            if(heap==bridge.query_heaps.end() || index>=heap->second.count)throw std::invalid_argument("查詢堆積或索引無效");
                            if(type==2){
                                // TIMESTAMP：取樣當下 GPU 時戳（與 GetTimestampFrequency 同一時基）。
                                // GPU 時戳以非同步取樣編進目前命令緩衝，不等 GPU 完成（同步取樣每次都讓 CPU 與 GPU 完全序列化）。
                                if(native.graphics_timestamp_supported())heap->second.futures[index]=native.graphics_timestamp_future();
                                else {heap->second.futures[index].reset();heap->second.timestamps[index]=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());}
                            }else if(c.op=="BeginQuery"sv){
                                auto& occlusion=heap->second.occlusion[index];
                                auto& arena=bridge.occlusion_arena;
                                if(!arena.buffer || arena.used+occlusion_slots>occlusion_arena_slots){
                                    // 未被繪製寫到的格子（繪製被略過等）要讀到 0，所以新的一塊先清零；用過的不回收重用。
                                    GraphicsResourceDesc d;d.dimension=1;d.width=occlusion_arena_slots*8;d.bind=0x80;arena.buffer=native.graphics_resource(d);
                                    native.graphics_write(GraphicsView{arena.buffer},std::vector<std::uint8_t>(d.width),d.width,d.width);arena.used=0;
                                }
                                occlusion.buffer=arena.buffer;occlusion.first=arena.used;occlusion.slots=0;
                                occlusion_heap=v[0];occlusion_index=index;
                            }else if(occlusion_heap==v[0] && occlusion_index==index)occlusion_heap=0;
                        }
                        else if(c.op=="ResolveQueryData"sv){
                            // (heap, type, start, count, destination, offset)：每個結果 8 bytes。
                            const auto heap=bridge.query_heaps.find(v[0]);const auto type=static_cast<std::uint32_t>(v[1]),start=static_cast<std::uint32_t>(v[2]),count=static_cast<std::uint32_t>(v[3]);
                            if(heap==bridge.query_heaps.end() || std::uint64_t{start}+count>heap->second.count)throw std::invalid_argument("ResolveQueryData 範圍無效");
                            std::vector<std::uint8_t> data(std::size_t{count}*8);bool unresolved=false;
                            // 遮擋查詢（OCCLUSION／BINARY_OCCLUSION）：可行時在 GPU 上加總並寫入目的緩衝，不同步讀回。
                            if(type<=1){
                                auto& destination=bridge.resources.at(v[4]);
                                tile_write_prepare(destination,v[4],v[5],std::uint64_t{count}*8);
                                if(destination.gpu){
                                    std::vector<GraphicsOcclusionQuery> queries(count);
                                    for(std::uint32_t i=0;i<count;++i){const auto& occlusion=heap->second.occlusion[start+i];queries[i]={occlusion.buffer,occlusion.slots,occlusion.first};}
                                    if(native.graphics_resolve_occlusion(queries,destination.gpu,v[5],type==1)){written.insert(v[4]);continue;}
                                }
                            }
                            for(std::uint32_t i=0;i<count;++i){
                                std::uint64_t value=0;
                                if(type==2){
                                    // 已就緒的非同步時戳寫回快取；未就緒先用上次的值，CPU 端目的地於 Signal 生效前補正。
                                    auto& future=heap->second.futures[start+i];
                                    if(future && future->done.load(std::memory_order_acquire)){heap->second.timestamps[start+i]=future->value.ticks;future.reset();}
                                    unresolved=unresolved || future;value=heap->second.timestamps[start+i];
                                }
                                else if(const auto& occlusion=heap->second.occlusion[start+i];occlusion.buffer){
                                    count_sync("resolve_occlusion");const auto samples=native.graphics_read(GraphicsView{occlusion.buffer});
                                    for(std::uint32_t slot=0;slot<occlusion.slots;++slot){std::uint64_t part;std::memcpy(&part,samples.data()+(std::size_t{occlusion.first}+slot)*8,8);value+=part;}
                                    if(type==1)value=value?1:0;
                                }
                                std::memcpy(data.data()+i*8,&value,8);
                            }
                            auto& destination=bridge.resources.at(v[4]);
                            if(destination.cpu && unresolved){
                                D3D12State::TimestampWrite write;write.address=destination.cpu+v[5];
                                write.futures.assign(heap->second.futures.begin()+start,heap->second.futures.begin()+start+count);
                                bridge.queue_states[self].timestamp_writes.push_back(std::move(write));
                            }
                            tile_write_prepare(destination,v[4],v[5],data.size());
                            if(destination.cpu)guest.write(GuestAddress{destination.cpu+v[5]},data);
                            else native.graphics_write_region(GraphicsView{destination.gpu},data,static_cast<std::uint32_t>(data.size()),static_cast<std::uint32_t>(data.size()),{static_cast<std::uint32_t>(v[5]),0,0,static_cast<std::uint32_t>(v[5]+data.size()),1,1});
                        }
                        else if(c.op=="Callback"sv){
                            // 建立在 D3D12 上的 API（DirectML）：以同一共用後端與資源對應執行；寫入的資源視同 UAV 寫入。
                            program->callbacks.at(static_cast<std::size_t>(v[0]))(native,[&](std::uint64_t object)->std::shared_ptr<GraphicsResource>{
                                const auto target=bridge.resources.find(object);if(target==bridge.resources.end())return {};
                                written.insert(object);tile_write_prepare(target->second,object,0,target->second.width);return gpu_resource(object);});
                        }
                        else if(c.op=="Dispatch"sv || c.op=="DispatchIndirectGpu"sv){
                            const auto p=bridge.pipelines.find(pipeline);if(p==bridge.pipelines.end() || !p->second.compute)throw std::invalid_argument("Dispatch 缺少運算管線");
                            if(pass_active)std::fprintf(stderr,"[d3d12_pass_cs] after_seq=%u pipeline=%#llx cs=%016llx\n",d3d12_pass_stats().sequence.load(std::memory_order_relaxed),
                                static_cast<unsigned long long>(pipeline),static_cast<unsigned long long>(p->second.shader?p->second.shader->debug_key:0));
                            // 診斷（X64ARM_TRACE_D3D12_READBACK=5）：每次運算派送列出管線、群組數，以及各個以根參數直接綁定且有 CPU 後備的緩衝
                            //（根 CBV 等）開頭 80 位元組，用來核對每幀常數在異常幀的內容。
                            if(static const bool roots_dump=[] {const auto* value=std::getenv("X64ARM_TRACE_D3D12_READBACK");return value && std::string_view(value)=="5";}();roots_dump){
                                std::string text;
                                for(std::size_t i=0;i<compute_roots.views.size() && i<8;++i){
                                    const auto address=compute_roots.views[i];if(!address)continue;
                                    const auto [object,offset]=replay_resource_at(address);if(!object)continue;
                                    const auto* found_resource=resource_of(object);if(!found_resource || !found_resource->cpu || offset+80>found_resource->width)continue;
                                    char part[64];std::snprintf(part,sizeof part," 根%zu=%llx+%llu:",i,static_cast<unsigned long long>(object),static_cast<unsigned long long>(offset));text+=part;
                                    try{const auto data=bytes(found_resource->cpu+offset,80);
                                        for(unsigned at=0;at<80;at+=4){std::uint32_t word;std::memcpy(&word,data.data()+at,4);std::snprintf(part,sizeof part,"%08x,",word);text+=part;}
                                    }catch(const std::exception&){}
                                }
                                std::fprintf(stderr,"d3d12_roots 管線=%llx 群組=%llu%s\n",static_cast<unsigned long long>(pipeline),static_cast<unsigned long long>(v[0]),text.c_str());
                            }
                            if(order_window())std::fprintf(stderr,"d3d12_order 運算 %s 管線=%llx 參數=%llu,%llu,%llu\n",std::string(c.op).c_str(),static_cast<unsigned long long>(pipeline),static_cast<unsigned long long>(v[0]),
                                static_cast<unsigned long long>(v.size()>1?v[1]:0),static_cast<unsigned long long>(v.size()>2?v[2]:0));
                            if(std::getenv("X64ARM_TRACE_D3D12_BIND_SPACE"))
                                std::fprintf(stderr,"d3d12_dispatch pipeline=%llx shader_ptr=%p root=%llx pso_root=%llx table0=%llx table1=%llx groups=%llu,%llu,%llu\n",
                                    static_cast<unsigned long long>(pipeline),static_cast<void*>(p->second.shader.get()),static_cast<unsigned long long>(compute_roots.root),
                                    static_cast<unsigned long long>(p->second.root),static_cast<unsigned long long>(compute_roots.tables[0]),static_cast<unsigned long long>(compute_roots.tables[1]),
                                    static_cast<unsigned long long>(v[0]),static_cast<unsigned long long>(v[1]),static_cast<unsigned long long>(v.size()>2?v[2]:0));
                            GraphicsStage stage;stage.explicit_uav_order=true;bind(stage,p->second.shader,compute_roots,signature_of(compute_roots),0,p->second);
                            // 診斷（X64ARM_TRACE_D3D12_MESH_INPUTS）：寫入「mesh 間接參數緩衝」的運算派送，列出著色器序號、群組數、UAV 與 SRV 繫結（每條管線前 3 次）。
                            if(const auto* traced=d3d12_traced_mesh_indirect().load(std::memory_order_relaxed);traced && stage.shader){
                                // 第二層：收尾運算（寫間接參數）所讀的計數緩衝（它的 t0）由上游的剔除運算寫入，同樣列出。
                                static std::atomic<const GraphicsResource*> counter{nullptr};
                                const auto* upstream=counter.load(std::memory_order_relaxed);
                                bool writes=false,writes_counter=false;for(const auto& view:stage.unordered){writes|=view.resource.get()==traced;writes_counter|=upstream && view.resource.get()==upstream;}
                                if(writes && stage.resources[0].resource && stage.resources[0].resource.get()!=traced)counter.store(stage.resources[0].resource.get(),std::memory_order_relaxed);
                                static std::mutex seen_mutex;static std::map<std::uint64_t,unsigned> seen;
                                if(writes_counter && !writes){
                                    unsigned count=0;{std::lock_guard lock(seen_mutex);count=seen[static_cast<std::uint64_t>(pipeline)^0x8000000000000000ULL]++;}
                                    if(count<2){
                                        std::fprintf(stderr,"[d3d12_mesh_inputs] cull compute pipeline=%llx shader=%p op=%.*s groups=%llu,%llu,%llu\n",static_cast<unsigned long long>(pipeline),static_cast<const void*>(stage.shader.get()),static_cast<int>(c.op.size()),c.op.data(),
                                            static_cast<unsigned long long>(v[0]),static_cast<unsigned long long>(v.size()>1?v[1]:0),static_cast<unsigned long long>(v.size()>2?v[2]:0));
                                        for(unsigned i=0;i<stage.unordered.size();++i)if(const auto& view=stage.unordered[i];view.resource)
                                            std::fprintf(stderr,"[d3d12_mesh_inputs]   u%u%s format=%u first=%u count=%u stride=%u size=%ux%ux%u\n",i,view.resource.get()==upstream?"*":"",view.format,view.first,view.count,view.stride,
                                                view.resource->desc.width,view.resource->desc.height,view.resource->desc.depth);
                                        for(unsigned i=0;i<64;++i)if(const auto& view=stage.resources[i];view.resource)
                                            std::fprintf(stderr,"[d3d12_mesh_inputs]   t%u format=%u first=%u count=%u stride=%u level=%u levels=%u size=%ux%ux%u dim=%u\n",i,view.format,view.first,view.count,view.stride,view.level,view.levels,
                                                view.resource->desc.width,view.resource->desc.height,view.resource->desc.depth,view.dimension);
                                        for(unsigned i=0;i<4;++i)if(stage.constants[i])std::fprintf(stderr,"[d3d12_mesh_inputs]   cb%u offset=%u width=%u\n",i,stage.constant_offsets[i],stage.constants[i]->desc.width);
                                        std::fprintf(stderr,"[d3d12_mesh_inputs]   tables=%zu samplers=%d\n",stage.tables.size(),stage.samplers[0]?1:0);
                                        // 深度金字塔（R16_FLOAT、多層 mip 的 2D 貼圖）：讀回幾層，列出像素數、最小／最大值與零值比例。
                                        for(unsigned i=0;i<8;++i)if(const auto& view=stage.resources[i];view.resource && view.format==54 && view.resource->desc.height>1){
                                            for(const unsigned level:{0U,1U,3U,6U,9U}){
                                                if(level>=std::max<std::uint32_t>(view.resource->desc.levels,1))continue;
                                                try{GraphicsView mip=view;mip.level=level;mip.levels=1;const auto data=native.graphics_read(mip);
                                                    float low=1e30F,high=-1e30F;std::size_t zeros=0,pixels=data.size()/2;
                                                    for(std::size_t at=0;at+2<=data.size();at+=2){std::uint16_t h=0;std::memcpy(&h,data.data()+at,2);
                                                        const int exponent=(h>>10)&31,mantissa=h&1023;float value=exponent==0?std::ldexp(static_cast<float>(mantissa),-24):exponent==31?1e30F:std::ldexp(static_cast<float>(mantissa+1024),exponent-25);
                                                        if(h&0x8000)value=-value;if(!(h&0x7fff))++zeros;low=std::min(low,value);high=std::max(high,value);}
                                                    std::fprintf(stderr,"[d3d12_mesh_inputs]   hzb t%u level=%u pixels=%zu min=%g max=%g zeros=%zu\n",i,level,pixels,static_cast<double>(low),static_cast<double>(high),zeros);
                                                }catch(const std::exception& error){std::fprintf(stderr,"[d3d12_mesh_inputs]   hzb t%u level=%u 讀回失敗：%s\n",i,level,error.what());}
                                            }
                                        }
                                    }
                                }
                                if(writes){
                                    unsigned count=0;{std::lock_guard lock(seen_mutex);count=seen[static_cast<std::uint64_t>(pipeline)]++;}
                                    if(count<3){
                                        std::fprintf(stderr,"[d3d12_mesh_inputs] writer compute pipeline=%llx shader=%p op=%.*s groups=%llu,%llu,%llu\n",static_cast<unsigned long long>(pipeline),static_cast<const void*>(stage.shader.get()),static_cast<int>(c.op.size()),c.op.data(),
                                            static_cast<unsigned long long>(v[0]),static_cast<unsigned long long>(v.size()>1?v[1]:0),static_cast<unsigned long long>(v.size()>2?v[2]:0));
                                        for(unsigned i=0;i<stage.unordered.size();++i)if(const auto& view=stage.unordered[i];view.resource)
                                            std::fprintf(stderr,"[d3d12_mesh_inputs]   u%u%s format=%u first=%u count=%u stride=%u size=%ux%ux%u\n",i,view.resource.get()==traced?"*":"",view.format,view.first,view.count,view.stride,
                                                view.resource->desc.width,view.resource->desc.height,view.resource->desc.depth);
                                        for(unsigned i=0;i<48;++i)if(const auto& view=stage.resources[i];view.resource)
                                            std::fprintf(stderr,"[d3d12_mesh_inputs]   t%u format=%u first=%u count=%u stride=%u level=%u levels=%u size=%ux%ux%u dim=%u\n",i,view.format,view.first,view.count,view.stride,view.level,view.levels,
                                                view.resource->desc.width,view.resource->desc.height,view.resource->desc.depth,view.dimension);
                                    }
                                }
                            }
                            if(pass_active)pass_inputs(stage,5,p->second.shader?p->second.shader->debug_key:0);
                            if(c.op=="DispatchIndirectGpu"sv)native.graphics_dispatch_indirect(stage,!c.views.empty() && c.views[0].resource?c.views[0].resource:gpu_resource(v[0]),static_cast<std::uint32_t>(v[1]));
                            else native.graphics_dispatch(stage,{static_cast<std::uint32_t>(v[0]),static_cast<std::uint32_t>(v[1]),static_cast<std::uint32_t>(v[2])});
                            // 同一診斷：派送後列出 SRV 與 UAV 資源，並讀回 480 寬以上的 2D UAV 紋理統計相異字數，找出寫出單一值的運算 pass。
                            if(pass_active){
                                std::string inputs;char cell[96];
                                for(unsigned i=0;i<stage.resources.size();++i)if(const auto& view=stage.resources[i];view.resource && view.resource->desc.dimension!=1){
                                    std::snprintf(cell,sizeof cell,"t%u=%p:%ux%u ",i,static_cast<const void*>(view.resource.get()),view.resource->desc.width,view.resource->desc.height);inputs+=cell;}
                                for(unsigned i=0;i<stage.unordered.size();++i){
                                    const auto& view=stage.unordered[i];if(!view.resource)continue;const auto& desc=view.resource->desc;
                                    if(desc.dimension==1){std::snprintf(cell,sizeof cell,"u%u=%p:buffer ",i,static_cast<const void*>(view.resource.get()));inputs+=cell;continue;}
                                    std::size_t distinct=0;std::uint32_t first=0;
                                    if(desc.dimension==3 && (desc.width>>view.level)>=480){
                                        try{GraphicsView whole{view.resource};whole.level=view.level;whole.slice=view.slice;whole.slices=1;const auto pixels=native.graphics_read(whole);
                                            std::set<std::uint32_t> words;const auto count=pixels.size()/4;
                                            for(std::size_t k=0;k<count;k+=std::max<std::size_t>(1,count/4096)){std::uint32_t word;std::memcpy(&word,pixels.data()+k*4,4);words.insert(word);}
                                            distinct=words.size();if(count)std::memcpy(&first,pixels.data(),4);
                                            const auto key=p->second.shader?p->second.shader->debug_key:0;char hex[17];std::snprintf(hex,sizeof hex,"%016llx",static_cast<unsigned long long>(key));
                                            if(static const char* const srv_keys=std::getenv("X64ARM_TRACE_D3D12_PASS_SRVS");srv_keys && key && std::string_view(srv_keys).find(hex)!=std::string_view::npos){
                                                std::filesystem::create_directories(d3d12_pass_stats().dir);char name[200];
                                                std::snprintf(name,sizeof name,"uav-%05u-%s-u%u-f%u-%ux%ux1.raw",d3d12_pass_stats().sequence.load(std::memory_order_relaxed),hex,i,view.format?view.format:desc.format,desc.width>>view.level,desc.height>>view.level);
                                                std::ofstream out(std::filesystem::path(d3d12_pass_stats().dir)/name,std::ios::binary);out.write(reinterpret_cast<const char*>(pixels.data()),static_cast<std::streamsize>(pixels.size()));
                                            }
                                        }catch(const std::exception&){}
                                    }
                                    std::snprintf(cell,sizeof cell,"u%u=%p:%ux%ux%u:f%u:d%zu:%08x ",i,static_cast<const void*>(view.resource.get()),desc.width>>view.level,desc.height>>view.level,desc.dimension==4?desc.depth:1U,view.format?view.format:desc.format,distinct,first);inputs+=cell;
                                }
                                std::fprintf(stderr,"[d3d12_pass_io] cs=%016llx %s\n",static_cast<unsigned long long>(p->second.shader?p->second.shader->debug_key:0),inputs.c_str());
                            }
                        }
                        else if(c.op=="WriteBufferImmediate"sv){
                            // 依命令順序把 32 位元值寫到 GPU 位址（遊戲常用來每幀歸零計數器／寫入標記）：CPU 端資源直接寫客體
                            // 記憶體，GPU 資源以排在目前命令流中的上傳完成，前面的 GPU 工作先執行、後面的命令看得到新值。
                            for(std::size_t at=0;at+16<=c.data.size();at+=16){
                                std::uint64_t location;std::uint32_t value;std::memcpy(&location,c.data.data()+at,8);std::memcpy(&value,c.data.data()+at+8,4);
                                const auto [object,offset]=resource_at(location);
                                if(!object)throw std::invalid_argument("WriteBufferImmediate 目的位址不屬於任何資源");
                                if(watch(c.op,object))trace("[d3d12] 監看 WriteBufferImmediate 資源=%llx+%llu 值=%u\n",static_cast<unsigned long long>(object),static_cast<unsigned long long>(offset),value);
                                const auto& d=bridge.resources.at(object);
                                if(d.dimension!=1 || (offset&3) || offset+4>d.width)throw std::invalid_argument("WriteBufferImmediate 目的範圍無效");
                                if(d.cpu){guest.store(GuestAddress{d.cpu+offset},32,value);continue;}
                                if(!d.gpu)throw std::invalid_argument("WriteBufferImmediate 目的資源沒有儲存");
                                if(d3d12_mapped_ranges(d,offset,4).empty())continue; // 未對映的磚：寫入丟棄
                                std::array<std::uint8_t,4> data;std::memcpy(data.data(),&value,4);
                                native.graphics_write_region(GraphicsView{d.gpu},data,4,4,{static_cast<std::uint32_t>(offset),0,0,static_cast<std::uint32_t>(offset+4),1,1});
                            }
                        }
                        else if(c.op=="CopyBufferRegion"sv || c.op=="CopyResource"sv){
                            const bool whole=c.op=="CopyResource"sv;const auto dst=v[0],src=whole?v[1]:v[2];
                            auto& d=bridge.resources.at(dst);auto& s=bridge.resources.at(src);
                            const auto dst_offset=whole?0:v[1],src_offset=whole?0:v[3],size=whole?std::min(d.width,s.width):v[4];
                            if(lane && !(d.dimension==1 && lane_pair(d,s)))leave_lane();
                            // 診斷（X64ARM_TRACE_D3D12_READBACK=4）：64 KiB 以上的緩衝複製，列出 CPU 端可見內容的非零字數與雜湊（每 16 個字取 1 個）：
                            // 來源在 CPU（上傳）時統計來源，目的在 CPU（讀回）時統計目的目前內容（前一次讀回的結果）。
                            if(static const bool content=[] {const auto* value=std::getenv("X64ARM_TRACE_D3D12_READBACK");return value && std::string_view(value)=="4";}();
                               content && d.dimension==1 && s.dimension==1 && size>=65536 && (s.cpu || d.cpu)){
                                const auto base=s.cpu?s.cpu+src_offset:d.cpu+dst_offset;std::uint64_t nonzero=0,hash=1469598103934665603ULL;
                                try{const auto data=bytes(base,static_cast<std::size_t>(size));
                                    for(std::size_t at=0;at+4<=data.size();at+=64){std::uint32_t word;std::memcpy(&word,data.data()+at,4);nonzero+=word!=0;hash=(hash^word)*1099511628211ULL;}
                                }catch(const std::exception&){}
                                std::fprintf(stderr,"d3d12_content %s 目的=%llx+%llu 來源=%llx+%llu 大小=%llu 非零=%llu 雜湊=%016llx\n",s.cpu?"上傳":"讀回",static_cast<unsigned long long>(dst),static_cast<unsigned long long>(dst_offset),
                                    static_cast<unsigned long long>(src),static_cast<unsigned long long>(src_offset),static_cast<unsigned long long>(size),static_cast<unsigned long long>(nonzero),static_cast<unsigned long long>(hash));
                            }
                            // 診斷：傾印那一幀列出每筆緩衝複製（目的／來源資源與位移、來源客體位址、內容雜湊與開頭 32 個字）。
                            if(pass_active && d.dimension==1 && s.dimension==1){
                                std::string words;std::uint64_t content_hash=0;const auto source_at=s.cpu?s.cpu+src_offset:0;
                                if(source_at)try{const auto content=bytes(source_at,static_cast<std::size_t>(std::min<std::uint64_t>(size,65536)));
                                    content_hash=UINT64_C(1469598103934665603);for(const auto byte:content)content_hash=(content_hash^byte)*UINT64_C(1099511628211);
                                    char cell[12];for(std::size_t k=0;k+4<=content.size() && k<128;k+=4){std::uint32_t word;std::memcpy(&word,content.data()+k,4);std::snprintf(cell,sizeof cell,"%x ",word);words+=cell;}
                                }catch(const std::exception&){words="讀取失敗";}
                                std::fprintf(stderr,"[d3d12_pass_copy] after_seq=%u 目的=%llx+%llu 目的寬=%llu 目的客體=%llx 來源=%llx+%llu 來源heap=%u 來源共享=%d 大小=%llu 來源客體=%llx 雜湊=%016llx 字=%s\n",d3d12_pass_stats().sequence.load(std::memory_order_relaxed),
                                    static_cast<unsigned long long>(dst),static_cast<unsigned long long>(dst_offset),static_cast<unsigned long long>(d.width),static_cast<unsigned long long>(d.cpu),static_cast<unsigned long long>(src),static_cast<unsigned long long>(src_offset),
                                    s.heap_type,s.host_shared?1:0,static_cast<unsigned long long>(size),static_cast<unsigned long long>(source_at),static_cast<unsigned long long>(content_hash),words.c_str());
                            }
                            if(order_window() && d.dimension==1 && s.dimension==1)std::fprintf(stderr,"d3d12_order 複製 目的=%llx+%llu(heap%u) 來源=%llx+%llu(heap%u) 大小=%llu\n",static_cast<unsigned long long>(dst),static_cast<unsigned long long>(dst_offset),d.heap_type,
                                static_cast<unsigned long long>(src),static_cast<unsigned long long>(src_offset),s.heap_type,static_cast<unsigned long long>(size));
                            // 診斷（X64ARM_TRACE_D3D12_DST_WIDTH=<位元組>）：複製到指定寬度的緩衝時列出來源堆積、位移與來源開頭值（追查 GPU 常數緩衝由誰填入）。
                            if(static const char* const width_text=std::getenv("X64ARM_TRACE_D3D12_DST_WIDTH");width_text){
                                static const auto width=std::strtoull(width_text,nullptr,10);
                                if(d.width==width){
                                    std::array<float,8> head{};if(s.cpu)guest.read(GuestAddress{s.cpu+src_offset},std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(head.data()),static_cast<std::size_t>(std::min<std::uint64_t>(32,size))));
                                    std::fprintf(stderr,"d3d12_dst %s 目的=%llx+%llu 來源=%llx+%llu 大小=%llu 來源heap=%u 來源CPU=%d 來源寬=%llu 開頭=%g,%g,%g,%g,%g,%g,%g,%g\n",std::string(c.op).c_str(),static_cast<unsigned long long>(dst),static_cast<unsigned long long>(dst_offset),
                                        static_cast<unsigned long long>(src),static_cast<unsigned long long>(src_offset),static_cast<unsigned long long>(size),s.heap_type,s.cpu?1:0,static_cast<unsigned long long>(s.width),head[0],head[1],head[2],head[3],head[4],head[5],head[6],head[7]);
                                }
                            }
                            // 診斷（X64ARM_TRACE_D3D12_READBACK=1）：GPU 緩衝小範圍複製到 READBACK 時，列出目的目前內容（上一次讀回的結果）。
                            static const bool trace_readback=std::getenv("X64ARM_TRACE_D3D12_READBACK")!=nullptr;
                            // 診斷（X64ARM_TRACE_D3D12_READBACK=3）：GPU 緩衝複製到 READBACK 前先等 GPU 完成並同步讀出來源開頭，
                            // 分辨來源在 GPU 上的實際內容與之後客體讀到的內容（會改變時序，只供因果對照）。
                            if(static const bool sync_source=[] {const auto* value=std::getenv("X64ARM_TRACE_D3D12_READBACK");return value && std::string_view(value)=="3";}();
                               sync_source && d.cpu && d.reads_back() && !s.cpu && s.gpu && size>=16 && size<=(1U<<20)){
                                native.graphics_flush(true);const auto data=native.graphics_read(GraphicsView{s.gpu});std::array<std::uint32_t,6> head{};
                                if(src_offset+24<=data.size())std::memcpy(head.data(),data.data()+src_offset,24);
                                std::fprintf(stderr,"d3d12_source src=%llx+%llu 目的=%llx+%llu 大小=%llu 來源=%08x,%08x,%08x,%08x,%08x,%08x\n",static_cast<unsigned long long>(src),static_cast<unsigned long long>(src_offset),
                                    static_cast<unsigned long long>(dst),static_cast<unsigned long long>(dst_offset),static_cast<unsigned long long>(size),head[0],head[1],head[2],head[3],head[4],head[5]);
                            }
                            if(trace_readback && d.cpu && d.reads_back()){
                                std::array<std::uint32_t,8> head{};guest.read(GuestAddress{d.cpu+dst_offset},std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(head.data()),static_cast<std::size_t>(std::min<std::uint64_t>(32,size))));
                                std::fprintf(stderr,"d3d12_readback 緩衝 src=%llx+%llu 來源CPU=%d 目的=%llx+%llu 大小=%llu host_shared=%d 目前=%08x,%08x,%08x,%08x,%08x,%08x,%08x 本次寫入=%d 本幀寫入=%d\n",static_cast<unsigned long long>(src),static_cast<unsigned long long>(src_offset),s.cpu?1:0,
                                    static_cast<unsigned long long>(dst),static_cast<unsigned long long>(dst_offset),static_cast<unsigned long long>(size),d.host_shared?1:0,head[0],head[1],head[2],head[3],head[4],head[5],head[6],
                                    written.contains(src)?1:0,frame_written.contains(src)?1:0);
                            }
                            if(watch(c.op,dst)){
                                std::array<std::uint32_t,3> head{};if(s.cpu && size>=12)guest.read(GuestAddress{s.cpu+src_offset},std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(head.data()),12));
                                trace("[d3d12] 監看 %s 目的=%llx+%llu 來源=%llx+%llu 大小=%llu 來源CPU=%d 開頭=%u,%u,%u\n",std::string(c.op).c_str(),static_cast<unsigned long long>(dst),static_cast<unsigned long long>(dst_offset),
                                    static_cast<unsigned long long>(src),static_cast<unsigned long long>(src_offset),static_cast<unsigned long long>(size),s.cpu?1:0,head[0],head[1],head[2]);
                            }
                            if(d.dimension!=1 || s.dimension!=1){
                                if(!whole || !d.gpu || !s.gpu)throw std::invalid_argument("CopyResource 紋理需兩端皆為 GPU 資源");
                                for(std::uint32_t level=0;level<s.levels;++level)for(std::uint32_t layer=0;layer<(s.dimension==4?1:s.depth);++layer){
                                    GraphicsView from{s.gpu};from.level=level;from.slice=layer;GraphicsView to{d.gpu};to.level=level;to.slice=layer;
                                    native.graphics_copy(to,from,{0,0,0},{0,0,0,std::max(1U,static_cast<std::uint32_t>(s.width>>level)),std::max(1U,s.height>>level),s.dimension==4?std::max(1U,s.depth>>level):1U});
                                }
                                continue;
                            }
                            if(dst_offset+size>UINT32_MAX || src_offset+size>UINT32_MAX)tile_write_prepare(d,dst,dst_offset,size);
                            // 零複製目的（READBACK 等）與 GPU 資源相同走 GPU blit：依命令順序在 GPU 時間軸寫入，完成後客體直接可見。
                            const bool gpu_destination=d.gpu && (!d.cpu || d.host_shared);
                            if(s.cpu && d.cpu && !(gpu_destination && s.host_shared)){const auto data=bytes(s.cpu+src_offset,static_cast<std::size_t>(size));guest.write(GuestAddress{d.cpu+dst_offset},data);continue;}
                            // 目的在 GPU：來源只上傳用到的範圍（或本來就在 GPU），以 GPU blit 複製，不經 CPU 讀回。
                            // 對照（X64ARM_D3D12_COPY_UPLOAD_SNAPSHOT=1，預設關閉）：零複製上傳來源複製到 GPU 目的時，在重播當下擷取位元組再寫入，
                            // 不讓 GPU 稍後才讀客體記憶體；用來判定「GPU 執行時來源已被客體改寫」是否為畫面缺漏的成因。
                            if(static const bool snapshot=[] {const auto* value=std::getenv("X64ARM_D3D12_COPY_UPLOAD_SNAPSHOT");return value && std::string_view(value)=="1";}();
                               snapshot && s.cpu && s.host_shared && !d.cpu && !d.reserved && d.gpu && size && dst_offset+size<=UINT32_MAX){
                                leave_lane();
                                const auto data=bytes(s.cpu+src_offset,static_cast<std::size_t>(size));
                                native.graphics_write_region(GraphicsView{d.gpu},data,static_cast<std::uint32_t>(data.size()),static_cast<std::uint32_t>(data.size()),
                                    {static_cast<std::uint32_t>(dst_offset),0,0,static_cast<std::uint32_t>(dst_offset+data.size()),1,1});
                                continue;
                            }
                            if(lane){
                                if(!size)continue;
                                GraphicsUpload upload;upload.target=d.gpu;upload.source=s.gpu;upload.source_offset=src_offset;upload.target_offset=dst_offset;upload.size=size;
                                if(lane_take(std::move(upload)))continue;
                            }
                            if(gpu_destination && size && dst_offset+size<=UINT32_MAX && src_offset+size<=UINT32_MAX){
                                const auto source=gpu_resource(src,src_offset,size);
                                // 保留緩衝未對映的磚：寫入丟棄，只複製已對映的區段。
                                for(const auto& [low,high]:d3d12_mapped_ranges(d,dst_offset,size))
                                    native.graphics_copy(GraphicsView{d.gpu},GraphicsView{source},{static_cast<std::uint32_t>(low),0,0},
                                        {static_cast<std::uint32_t>(src_offset+(low-dst_offset)),0,0,static_cast<std::uint32_t>(src_offset+(high-dst_offset)),1,1});
                                if(d.host_shared)written.insert(dst);
                                continue;
                            }
                            if(!s.cpu)count_sync(d.cpu?"buffer_to_readback":"buffer_gpu_roundtrip");
                            const auto data=s.cpu?bytes(s.cpu+src_offset,static_cast<std::size_t>(size)):[&]{GraphicsView range{s.gpu};range.first=static_cast<std::uint32_t>(src_offset);range.count=static_cast<std::uint32_t>(size);return native.graphics_read(range);}();
                            if(d.cpu){guest.write(GuestAddress{d.cpu+dst_offset},data);continue;}
                            native.graphics_write_region(GraphicsView{d.gpu},data,static_cast<std::uint32_t>(size),static_cast<std::uint32_t>(size),{static_cast<std::uint32_t>(dst_offset),0,0,static_cast<std::uint32_t>(dst_offset+size),1,1});
                        }
                        else if(c.op=="CopyTextureRegion"sv){
                            // 足跡（緩衝）↔ 紋理子資源；兩端皆為紋理時以 GPU 複製。
                            const auto location=[&](std::size_t at){std::uint64_t resource;std::memcpy(&resource,c.data.data()+at,8);std::uint32_t type,sub;std::memcpy(&type,c.data.data()+at+8,4);std::memcpy(&sub,c.data.data()+at+16,4);return std::tuple{resource,type,sub};};
                            const auto [dst,dst_type,dst_sub]=location(0);const auto [src,src_type,src_sub]=location(48);
                            const auto footprint=[&](std::size_t at){std::uint64_t offset;std::memcpy(&offset,c.data.data()+at+16,8);std::array<std::uint32_t,5> f;std::memcpy(f.data(),c.data.data()+at+24,20);return std::pair{offset,f};};
                            auto& d=bridge.resources.at(dst);auto& s=bridge.resources.at(src);
                            if(lane && !(d.dimension!=1 && dst_type==0 && src_type==1 && lane_pair(d,s)))leave_lane();
                            if(d.dimension==1)tile_write_prepare(d,dst,0,d.width);
                            const auto x=static_cast<std::uint32_t>(v[1]),y=static_cast<std::uint32_t>(v[2]),z=static_cast<std::uint32_t>(v[3]);
                            const auto source_box=[&](std::array<std::uint32_t,3> extent,std::uint32_t format){
                                std::array<std::uint32_t,6> box{0,0,0,extent[0],extent[1],extent[2]};
                                if(c.data.size()>=120)std::memcpy(box.data(),c.data.data()+96,24);
                                const bool compressed=graphics_format_bc_family(format)!=0;
                                for(unsigned axis=0;axis<3;++axis){
                                    const auto limit=compressed && axis<2?(std::uint64_t{extent[axis]}+3U)&~UINT64_C(3):extent[axis];
                                    if(box[axis]>box[axis+3] || box[axis+3]>limit)throw std::invalid_argument("CopyTextureRegion 來源範圍越界");
                                }
                                if(box[0]==box[3] || box[1]==box[4] || box[2]==box[5])return box;
                                if(compressed)for(unsigned axis=0;axis<2;++axis)
                                    if(box[axis]%4 || (box[axis+3]%4 && box[axis+3]!=extent[axis]))throw std::invalid_argument("CopyTextureRegion 來源未對齊壓縮區塊或 mip 邊緣");
                                return box;
                            };
                            // 子資源 → (mip, 陣列層, 平面)；平面式深度模板的 stencil 平面接在深度平面之後。
                            struct Subresource {std::uint32_t level,layer,plane,format,flags;};
                            const auto subresource=[](const D3D12State::Resource& r,std::uint32_t sub){
                                const auto layers=r.dimension==4?1U:std::max(1U,r.depth);const auto per_plane=r.levels*layers;
                                const auto plane=sub/per_plane,planes=d3d12_format_planes(r.format);
                                if(plane>=planes)throw std::invalid_argument("CopyTextureRegion 子資源越界（子資源 "+std::to_string(sub)+"、格式 "+std::to_string(r.format)+
                                    "、維度 "+std::to_string(r.dimension)+"、mip "+std::to_string(r.levels)+"、層 "+std::to_string(r.depth)+"）");
                                const std::uint32_t flags=planes==2?(plane?graphics_view_stencil_plane:graphics_view_depth_plane):0U;
                                return Subresource{sub%r.levels,(sub/r.levels)%layers,plane,d3d12_plane_format(r.format,plane),flags};
                            };
                            const auto extent=[&](const D3D12State::Resource& r,std::uint32_t sub){
                                const auto level=subresource(r,sub).level;
                                return std::array<std::uint32_t,3>{std::max(1U,static_cast<std::uint32_t>(r.width>>level)),std::max(1U,r.height>>level),r.dimension==4?std::max(1U,r.depth>>level):1U};
                            };
                            const auto buffer_region=[&](const D3D12State::Resource& resource,std::uint64_t base,const std::array<std::uint32_t,5>& f,std::array<std::uint32_t,3> origin,std::array<std::uint32_t,3> size){
                                const auto full=graphics_format_pitch(f[0],f[1],f[2]),copy=graphics_format_pitch(f[0],size[0],size[1]);
                                const auto block=graphics_format_bc_family(f[0])?4U:1U,element=graphics_format_pitch(f[0],1,1)[0];
                                if(origin[0]%block || origin[1]%block || f[4]<full[0])throw std::invalid_argument("CopyTextureRegion 足跡列距或區塊對齊無效");
                                for(unsigned axis=0;axis<3;++axis)if(origin[axis]>f[axis+1] || size[axis]>f[axis+1]-origin[axis])throw std::invalid_argument("CopyTextureRegion 足跡範圍越界");
                                const auto image=std::uint64_t{f[4]}*full[1];
                                const auto add=[&](std::uint64_t& total,std::uint64_t n,std::uint64_t stride){
                                    if(total>resource.width || (n && stride>(resource.width-total)/n))throw std::invalid_argument("CopyTextureRegion 足跡超出緩衝");total+=n*stride;
                                };
                                auto start=base;add(start,origin[2],image);add(start,origin[1]/block,f[4]);add(start,origin[0]/block,element);
                                auto end=start;add(end,size[2]-1,image);add(end,copy[1]-1,f[4]);add(end,1,copy[0]);const auto span=end-start;
                                return std::array<std::uint64_t,3>{start,image,span};
                            };
                            if(dst_type==0 && src_type==1){
                                const auto [offset,f]=footprint(48);const auto dst_part=subresource(d,dst_sub);const auto level=dst_part.level,layer=dst_part.layer;
                                const auto box=source_box({f[1],f[2],f[3]},f[0]);const std::array<std::uint32_t,3> size{box[3]-box[0],box[4]-box[1],box[5]-box[2]};
                                if(!size[0] || !size[1] || !size[2])continue;
                                const auto bounds=extent(d,dst_sub);const std::array<std::uint32_t,3> origin{x,y,z};
                                const bool compressed=graphics_format_bc_family(d.format) && graphics_format_bc_family(d.format)==graphics_format_bc_family(f[0]);
                                for(unsigned axis=0;axis<3;++axis){
                                    const auto limit=compressed && axis<2?(std::uint64_t{bounds[axis]}+3U)&~UINT64_C(3):bounds[axis];
                                    const auto end=std::uint64_t{origin[axis]}+size[axis];
                                    if(origin[axis]>=bounds[axis] || end>limit || (compressed && axis<2 && (origin[axis]%4 || (end%4 && end!=bounds[axis])))){
                                    char detail[384];std::snprintf(detail,sizeof detail,
                                        "CopyTextureRegion 紋理目的範圍越界：dst_format=%u sub=%u bounds=%u,%u,%u origin=%u,%u,%u size=%u,%u,%u src_format=%u footprint=%u,%u,%u pitch=%u box=%u",
                                        d.format,dst_sub,bounds[0],bounds[1],bounds[2],x,y,z,size[0],size[1],size[2],f[0],f[1],f[2],f[3],f[4],c.data.size()>=120?1U:0U);
                                    throw std::invalid_argument(detail);
                                    }
                                }
                                const auto pitch=graphics_format_pitch(f[0],size[0],size[1]);const auto region=buffer_region(s,offset,f,{box[0],box[1],box[2]},size);
                                // BC 的尾端區塊完整搬移；宿主 API 的區域則須使用邏輯 mip 邊緣。
                                const std::array<std::uint32_t,6> destination{x,y,z,
                                    static_cast<std::uint32_t>(std::min(std::uint64_t{x}+size[0],std::uint64_t{bounds[0]})),
                                    static_cast<std::uint32_t>(std::min(std::uint64_t{y}+size[1],std::uint64_t{bounds[1]})),z+size[2]};
                                // 範圍複製仍走同一個零複製入口；來源位移與 image pitch 依完整足跡計算。
                                if(s.host_shared && s.gpu && d.gpu && region[1]<=UINT32_MAX){
                                    GraphicsView view{d.gpu};view.level=level;view.slice=layer;view.flags=dst_part.flags;
                                    if(D3D12Submitter::tracing() && d3d12_submitter_)d3d12_submitter_->stats.texture_copies.fetch_add(1,std::memory_order_relaxed);
                                    if(lane){
                                        GraphicsUpload upload;upload.target=d.gpu;upload.source=s.gpu;upload.level=level;upload.slice=layer;
                                        upload.source_offset=region[0];upload.row=f[4];upload.image=static_cast<std::uint32_t>(region[1]);upload.box=destination;
                                        if(lane_take(std::move(upload)))continue;
                                    }
                                    if(native.graphics_copy_buffer_texture(view,GraphicsView{s.gpu},region[0],f[4],static_cast<std::uint32_t>(region[1]),destination,true))continue;
                                }
                                leave_lane();
                                std::vector<std::uint8_t> data(std::size_t{pitch[0]}*pitch[1]*size[2]);
                                // 來源在 GPU（DEFAULT 堆積）時讀回足跡範圍；CPU 後備則逐列直接讀入，不另配置每列暫存。
                                std::vector<std::uint8_t> staged;
                                if(!s.cpu && s.gpu){count_sync("upload_from_gpu_footprint");GraphicsView range{s.gpu};range.first=static_cast<std::uint32_t>(region[0]);range.count=static_cast<std::uint32_t>(region[2]);staged=native.graphics_read(range);}
                                for(std::uint32_t slice=0;slice<size[2];++slice)for(std::uint32_t row=0;row<pitch[1];++row){
                                    const auto from=region[0]+std::uint64_t{slice}*region[1]+std::uint64_t{row}*f[4];auto* target=data.data()+(std::size_t{slice}*pitch[1]+row)*pitch[0];
                                    if(s.cpu)guest.read(GuestAddress{s.cpu+from},std::span<std::uint8_t>(target,pitch[0]));
                                    else if(from-region[0]+pitch[0]<=staged.size())std::memcpy(target,staged.data()+(from-region[0]),pitch[0]);
                                }
                                GraphicsView view{d.gpu};view.level=level;view.slice=layer;view.flags=dst_part.flags;
                                native.graphics_write_region(view,data,pitch[0],pitch[0]*pitch[1],destination);
                            }else if(dst_type==1 && src_type==0){
                                const auto [offset,f]=footprint(0);const auto src_part=subresource(s,src_sub);const auto level=src_part.level,layer=src_part.layer;
                                const auto bounds=extent(s,src_sub);const auto box=source_box(bounds,src_part.format);const std::array<std::uint32_t,3> size{box[3]-box[0],box[4]-box[1],box[5]-box[2]};
                                if(!size[0] || !size[1] || !size[2])continue;
                                const auto region=buffer_region(d,offset,f,{x,y,z},size);const auto copy_pitch=graphics_format_pitch(src_part.format,size[0],size[1]);
                                // 診斷（X64ARM_TRACE_D3D12_READBACK=1）：小紋理讀回到 CPU 可見緩衝時，列出目的位置目前的內容（上一次讀回的結果）。
                                static const bool trace_readback=std::getenv("X64ARM_TRACE_D3D12_READBACK")!=nullptr;
                                if(trace_readback && d.cpu){
                                    std::array<std::uint32_t,4> head{};guest.read(GuestAddress{d.cpu+offset},std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(head.data()),16));
                                    std::fprintf(stderr,"d3d12_readback 紋理 src=%llx %ux%u fmt=%u 目的=%llx+%llu host_shared=%d box=%d 目前=%08x,%08x,%08x,%08x\n",static_cast<unsigned long long>(src),static_cast<unsigned>(s.width),s.height,s.format,
                                        static_cast<unsigned long long>(dst),static_cast<unsigned long long>(offset),d.host_shared?1:0,c.data.size()>=120?1:0,head[0],head[1],head[2],head[3]);
                                }
                                // 零複製目的（整個子資源、無來源範圍）：GPU blit 寫入，提交完成後客體直接可見（Map 時等寫入完成）。
                                if(d.gpu && s.gpu && region[1]<=UINT32_MAX){
                                    GraphicsView view{s.gpu};view.level=level;view.slice=layer;view.flags=src_part.flags;
                                    auto logical_box=box;logical_box[3]=std::min(box[3],bounds[0]);logical_box[4]=std::min(box[4],bounds[1]);
                                    if(native.graphics_copy_buffer_texture(view,GraphicsView{d.gpu},region[0],f[4],static_cast<std::uint32_t>(region[1]),logical_box,false)){written.insert(dst);continue;}
                                }
                                count_sync("texture_to_readback");GraphicsView view{s.gpu};view.level=level;view.slice=layer;view.flags=src_part.flags;const auto data=native.graphics_read(view);
                                const auto pitch=graphics_format_pitch(src_part.format,bounds[0],bounds[1]);const auto block=graphics_format_bc_family(src_part.format)?4U:1U,element=graphics_format_pitch(src_part.format,1,1)[0];
                                if(box[0]%block || box[1]%block)throw std::invalid_argument("CopyTextureRegion 紋理來源未對齊區塊");
                                const auto start=(std::uint64_t{box[2]}*pitch[1]+box[1]/block)*pitch[0]+std::uint64_t{box[0]/block}*element;
                                for(std::uint32_t slice=0;slice<size[2];++slice)for(std::uint32_t row=0;row<copy_pitch[1];++row){
                                    const auto from=start+(std::uint64_t{slice}*pitch[1]+row)*pitch[0],to=region[0]+std::uint64_t{slice}*region[1]+std::uint64_t{row}*f[4];
                                    if(from>data.size() || copy_pitch[0]>data.size()-from)throw std::invalid_argument("CopyTextureRegion 紋理讀回來源不足");
                                    const auto line=std::span<const std::uint8_t>(data).subspan(static_cast<std::size_t>(from),copy_pitch[0]);
                                    if(d.cpu)guest.write(GuestAddress{d.cpu+to},line);else native.graphics_write_region(GraphicsView{d.gpu},line,copy_pitch[0],copy_pitch[0],{static_cast<std::uint32_t>(to),0,0,static_cast<std::uint32_t>(to+line.size()),1,1});
                                }
                            }else if(dst_type==0 && src_type==0){
                                const auto dst_part=subresource(d,dst_sub),src_part=subresource(s,src_sub);
                                GraphicsView to{d.gpu};to.level=dst_part.level;to.slice=dst_part.layer;GraphicsView from{s.gpu};from.level=src_part.level;from.slice=src_part.layer;
                                const auto bounds=extent(s,src_sub);const auto box=source_box(bounds,src_part.format);
                                if(box[0]==box[3] || box[1]==box[4] || box[2]==box[5])continue;
                                if(src_part.flags || dst_part.flags){
                                    // 平面式深度模板：Metal 的紋理間 blit 會一起搬兩個平面，改為讀出來源平面再寫入目的平面。
                                    // 單一平面可與元素大小相同的一般格式互拷（例如 stencil 平面 ↔ R8_UINT、深度平面 ↔ R32_FLOAT）。
                                    if(graphics_format_bytes(src_part.format)!=graphics_format_bytes(dst_part.format) || graphics_format_bc_family(src_part.format) || graphics_format_bc_family(dst_part.format))
                                        throw std::invalid_argument("CopyTextureRegion 深度模板平面與目的格式大小不相容（"+std::to_string(src_part.format)+" → "+std::to_string(dst_part.format)+"）");
                                    from.flags=src_part.flags;to.flags=dst_part.flags;
                                    // D24 的深度平面要在 24 位元 UNORM 與 Metal 浮點深度間轉換，只能走讀回；其餘在 GPU 上以平面 blit 完成。
                                    const bool packed24=(s.format>=44 && s.format<=47 && src_part.plane==0) || (d.format>=44 && d.format<=47 && dst_part.plane==0);
                                    if(!packed24){native.graphics_copy(to,from,{x,y,z},box);continue;}
                                    count_sync("depth_stencil_plane_copy");
                                    const auto data=native.graphics_read(from);const auto element=graphics_format_bytes(src_part.format);
                                    const auto full_row=std::size_t{bounds[0]}*element,line=std::size_t{box[3]-box[0]}*element;
                                    std::vector<std::uint8_t> region(line*(box[4]-box[1]));
                                    for(std::uint32_t row=box[1];row<box[4];++row)std::memcpy(region.data()+(row-box[1])*line,data.data()+row*full_row+box[0]*element,line);
                                    native.graphics_write_region(to,region,static_cast<std::uint32_t>(line),static_cast<std::uint32_t>(region.size()),{x,y,0,x+box[3]-box[0],y+box[4]-box[1],1});
                                    continue;
                                }
                                native.graphics_copy(to,from,{x,y,z},box);
                            }else if(dst_type==1 && src_type==1){
                                const auto [source_offset,sf]=footprint(48);const auto [destination_offset,df]=footprint(0);
                                const auto box=source_box({sf[1],sf[2],sf[3]},sf[0]);const std::array<std::uint32_t,3> size{box[3]-box[0],box[4]-box[1],box[5]-box[2]};
                                if(!size[0] || !size[1] || !size[2])continue;
                                const auto from=buffer_region(s,source_offset,sf,{box[0],box[1],box[2]},size),to=buffer_region(d,destination_offset,df,{x,y,z},size);
                                const auto pitch=graphics_format_pitch(sf[0],size[0],size[1]);
                                if(pitch!=graphics_format_pitch(df[0],size[0],size[1]))throw std::invalid_argument("CopyTextureRegion 足跡格式大小不相容");
                                // 先保存整個來源範圍，確保兩個 footprint 引用同一個 CPU 緩衝時不覆蓋尚未讀取的列。
                                std::vector<std::uint8_t> staged;
                                if(s.cpu)staged=bytes(s.cpu+from[0],static_cast<std::size_t>(from[2]));
                                else {GraphicsView range{s.gpu};range.first=static_cast<std::uint32_t>(from[0]);range.count=static_cast<std::uint32_t>(from[2]);staged=native.graphics_read(range);}
                                for(std::uint32_t slice=0;slice<size[2];++slice)for(std::uint32_t row=0;row<pitch[1];++row){
                                    const auto at=std::uint64_t{slice}*from[1]+std::uint64_t{row}*sf[4],target=to[0]+std::uint64_t{slice}*to[1]+std::uint64_t{row}*df[4];
                                    const auto line=std::span<const std::uint8_t>(staged).subspan(static_cast<std::size_t>(at),pitch[0]);
                                    if(d.cpu)guest.write(GuestAddress{d.cpu+target},line);else native.graphics_write_region(GraphicsView{d.gpu},line,pitch[0],pitch[0],{static_cast<std::uint32_t>(target),0,0,static_cast<std::uint32_t>(target+line.size()),1,1});
                                }
                            }else throw std::invalid_argument("CopyTextureRegion 位置型別無效");
                        }
                        else if(c.op=="DiscardResource"sv && discard_loads && v.size()>1 && !v[1]){
                            if(const auto target=bridge.resources.find(v[0]);target!=bridge.resources.end() && target->second.gpu){
                                const auto& desc=target->second.gpu->desc;
                                if(desc.dimension==3 && desc.levels<=1 && desc.layers<=1 && (desc.bind&0x60U) && discarded.size()<64 &&
                                   std::find(discarded.begin(),discarded.end(),target->second.gpu.get())==discarded.end())discarded.push_back(target->second.gpu.get());
                            }
                        }
                        else if(c.op=="ResourceBarrier"sv){if(!c.data.empty()){
                            for(std::size_t i=2;i<v.size() && !discarded.empty();++i)
                                if(const auto target=bridge.resources.find(v[i]);target!=bridge.resources.end())std::erase(discarded,target->second.gpu.get());
                            if(!tracked_clears.resources.empty()){
                                if(c.data[0]&4)tracked_clears.settle();
                                else for(std::size_t i=2;i<v.size() && !tracked_clears.resources.empty();++i){
                                    const auto target=bridge.resources.find(v[i]);
                                    if(target==bridge.resources.end() || !target->second.gpu)tracked_clears.settle();else tracked_clears.settle(target->second.gpu);
                                }
                            }
                            if(c.data[0]&1)native.graphics_uav_barrier();if(c.data[0]&2)native.graphics_transition_barrier();}}
                        else if(c.op=="SetDescriptorHeaps"sv){
                            bound_heaps={};
                            for(const auto object:c.values)if(const auto heap_entry=bridge.heaps.find(object);heap_entry!=bridge.heaps.end() && heap_entry->second.type<=1)bound_heaps[heap_entry->second.type]=&heap_entry->second;
                        }
                        // ClearState：命令清單狀態回到剛建立（或 Reset）時的預設值——運算與繪圖根簽章及根參數、管線（設為參數，可為空）、
                        // IA／RS／OM（拓撲、頂點／索引緩衝、視埠、剪裁、輸出目標、混合係數、模板參考等都在 draw 內）、描述元堆積、
                        // 串流輸出目標與述詞。draw 整份重建後，槽位清除範圍與管線快取一併歸零。
                        else if(c.op=="ClearState"sv){
                            if(in_bundle)throw std::invalid_argument("ClearState 不可用於 bundle");
                            compute_roots=Roots{};graphics_roots=Roots{};pipeline=v[0];
                            draw=GraphicsDraw{};draw.explicit_uav_order=true;draw_extents={};draw_bindings={};draw_pipeline=0;target_count=0;
                            bound_heaps={};stream_bindings={};predicate_skip=false;predicate_gpu.reset();
                        }
                        else if(c.op=="SetName"sv || c.op=="SetMarker"sv || c.op=="BeginEvent"sv || c.op=="EndEvent"sv || c.op=="DiscardResource"sv){
                            // 診斷：傾印那一幀列出 PIX 事件的開始／結束與名稱（資料可能是寬字元、ANSI 或 PIX3 二進位區塊：取最長的一段可列印字元）。
                            if(pass_active && c.op!="SetName"sv && c.op!="DiscardResource"sv){
                                std::string best;
                                for(const std::size_t step:{std::size_t{1},std::size_t{2}}){
                                    std::string run;
                                    for(std::size_t i=0;i<=c.data.size();i+=step){
                                        const bool printable=i<c.data.size() && c.data[i]>=32 && c.data[i]<127 && (step==1 || (i+1<c.data.size() && c.data[i+1]==0));
                                        if(printable){run.push_back(static_cast<char>(c.data[i]));continue;}
                                        if(run.size()>best.size())best=run;
                                        run.clear();
                                    }
                                }
                                std::fprintf(stderr,"[d3d12_pass_event] after_seq=%u %.*s %s\n",d3d12_pass_stats().sequence.load(std::memory_order_relaxed),static_cast<int>(c.op.size()),c.op.data(),best.c_str());
                            }
                        }
                        else report("List."+std::string(c.op));
                        }catch(const std::invalid_argument& error){if(!d3d12_skip_command(c.op,error.what()))throw;note("d3d12_note=略過命令 "+std::string(c.op)+"："+error.what());}
                        catch(const std::out_of_range& error){if(!d3d12_skip_command(c.op,error.what()))throw;note("d3d12_note=略過命令 "+std::string(c.op)+"："+error.what());}
                    }
                    if(D3D12ReplayCost::enabled())D3D12ReplayCost::instance().mark({});
                    if(pass_active && pass_draws){pass_dump(pass_target,"after");pass_draws=0;pass_target={};}
                }
                // 預設非同步：提交後不等 GPU（CPU 準備下一批與 GPU 執行重疊）；讀回延到此佇列下一個 Signal 完成時。
                // X64ARM_D3D12_SYNC_SUBMIT=1 回到每次提交都等 GPU 完成的同步模式。
                static const bool sync_submit=[] {const auto* value=std::getenv("X64ARM_D3D12_SYNC_SUBMIT");return value && std::string_view(value)=="1";}();
                // 全程都在通道內：完成旗標就是這批上傳的；沒有任何複製時沿用佇列先前的狀態。
                if(lane)submit_lane();
                else if(sync_submit){
                    native.graphics_flush(true);
                    for(const auto object:written)if(bridge.resources.at(object).reads_back())read_back(object);
                }else{
                    if(static const bool trace_readback=std::getenv("X64ARM_TRACE_D3D12_READBACK")!=nullptr;trace_readback)frame_written.insert(written.begin(),written.end());
                    auto& queue_state=bridge.queue_states[self];queue_state.done=native.graphics_fence();queue_state.lane=false;
                    if(upload_race && !race_samples.empty())race_batches.push_back({queue_state.done,std::move(race_samples),race_sequence,d3d12_scene_frames().load(std::memory_order_relaxed),false});
                    for(const auto object:written)if(auto& r=bridge.resources.at(object);r.reads_back()){
                        if(r.host_shared){const std::lock_guard lock(bridge.resource_lock(object));r.gpu_writes=queue_state.done;}else queue_state.readbacks.push_back(object);}
                }
            }catch(const std::exception& error){
                trace("[d3d12] ExecuteCommandLists 失敗（%s）：%s\n",failed_op.c_str(),error.what());
                // 診斷（X64ARM_TRACE_GRAPHICS_ERRORS=1）：清單其餘命令因此略過，前 32 次失敗也印出，不必開啟完整 D3D12 追蹤。
                if(static std::atomic<unsigned> printed{0};trace_graphics_errors && !trace_d3d12 && printed.fetch_add(1,std::memory_order_relaxed)<32)
                    std::fprintf(stderr,"[d3d12] ExecuteCommandLists 失敗（%s）：%s\n",failed_op.c_str(),error.what());
                note(std::string("d3d12_note=ExecuteCommandLists 失敗：")+error.what());
                // 失敗之前收集的複製仍要執行，與共用佇列上已編入的命令相同。
                if(lane)try{submit_lane();}catch(const std::exception& failure){note(std::string("d3d12_note=上傳通道提交失敗：")+failure.what());}
            }
            return finish(0);
        }
        report(symbol);return finish(not_implemented);
    }
    report(symbol);return finish(not_implemented);
}
void WindowsServices::trace_d3d12_fences(std::FILE* out) const {
    if(!out || !d3d12_)return;
    try{
        for(const auto& [object,fence]:d3d12_->fences){
            if(!fence)continue;
            std::fprintf(out,"  d3d12_fence object=%llx value=%llu submitted=%llu requested=%llu queries=%llu waits=%zu events=",static_cast<unsigned long long>(object),
                static_cast<unsigned long long>(fence->value.load(std::memory_order_acquire)),static_cast<unsigned long long>(fence->submitted.load(std::memory_order_acquire)),
                static_cast<unsigned long long>(fence->requested.load(std::memory_order_relaxed)),static_cast<unsigned long long>(fence->queries.load(std::memory_order_relaxed)),fence->waits.size());
            for(const auto& [value,handle]:fence->events)std::fprintf(out,"%llx@%llu ",static_cast<unsigned long long>(handle),static_cast<unsigned long long>(value));
            std::fputc('\n',out);
        }
        // IoRing：待提交、已完成未取走的項目數與完成事件（DirectStorage 以它讀檔；完成卻沒人取走或事件未觸發時載入會停住）。
        for(const auto& [handle,ring]:io_rings_){
            const auto event=runtime_.wait_objects.find(ring.event);
            std::fprintf(out,"  io_ring handle=%llx pending=%zu completions=%zu capacity=%u/%u event=%llx signaled=%d\n",static_cast<unsigned long long>(handle),ring.pending.size(),ring.completions.size(),
                ring.submission,ring.completion,static_cast<unsigned long long>(ring.event),event==runtime_.wait_objects.end()?-1:static_cast<int>(runtime_.wait_state(event->second).signaled()));
        }
        {const auto stats=gpu_memory_stats();std::fprintf(out,"  gpu_memory limit=%llu used=%llu peak=%llu allocations=%llu largest_free=%llu failures=%llu failed_bytes=%llu\n",static_cast<unsigned long long>(stats.limit),
            static_cast<unsigned long long>(stats.used),static_cast<unsigned long long>(stats.peak),static_cast<unsigned long long>(stats.allocations),static_cast<unsigned long long>(stats.largest_free),
            static_cast<unsigned long long>(stats.failures),static_cast<unsigned long long>(stats.failed_bytes));}
        {const auto& mutex=graphics_mutex();std::fprintf(out,"  graphics_mutex owner=%lx waiters=%u caller=%lx\n",static_cast<unsigned long>(mutex.owner_snapshot()),mutex.waiter_snapshot(),static_cast<unsigned long>(GraphicsMutex::caller_id()));}
        // 待套用的 GPU 完成通知：依佇列（order）列出筆數與第一筆的完成旗標；同佇列前面未完成會擋住後面的套用。
        std::map<std::uint64_t,std::array<std::size_t,3>> by_order; // {筆數, 已完成, 第一筆已完成}
        for(const auto& signal:gpu_signals_){auto& entry=by_order[signal.order];const bool done=!signal.done || signal.done->load(std::memory_order_acquire);
            if(!entry[0])entry[2]=done;++entry[0];entry[1]+=done;}
        for(const auto& [order,entry]:by_order)std::fprintf(out,"  gpu_signal order=%llx pending=%zu done=%zu first_done=%zu\n",static_cast<unsigned long long>(order),entry[0],entry[1],entry[2]);
        if(d3d12_submitter_){
            auto& submitter=*d3d12_submitter_;
            std::fprintf(out,"  d3d12_submitter pending_signals=%llu\n",static_cast<unsigned long long>(submitter.pending_signals.load(std::memory_order_acquire)));
            // 每個佇列第一個尚未重播的工作（方法、引數、相依是否就緒）；取不到提交鎖就略過，不阻塞排程。
            if(std::unique_lock lock(submitter.mutex,std::try_to_lock);lock.owns_lock()){
                std::fprintf(out,"  d3d12_submitter jobs=%zu queued=%llu finished=%llu\n",submitter.jobs.size(),static_cast<unsigned long long>(submitter.queued),static_cast<unsigned long long>(submitter.finished));
                std::set<std::uint64_t> shown;
                for(const auto& job:submitter.jobs)if(shown.insert(job.queue).second)
                    std::fprintf(out,"  d3d12_job queue=%llx method=%s args=%llx,%llx,%llu ready=%d\n",static_cast<unsigned long long>(job.queue),job.method?std::string(job.method->symbol).c_str():"?",
                        static_cast<unsigned long long>(job.arguments[0]),static_cast<unsigned long long>(job.arguments[1]),static_cast<unsigned long long>(job.arguments[2]),
                        !job.dependency || job.dependency->load(std::memory_order_acquire)?1:0);
            }else std::fprintf(out,"  d3d12_submitter busy\n");
        }
    }catch(const std::exception&){}
}
}
