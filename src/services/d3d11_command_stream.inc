// D3D11 命令串流（X64ARM_D3D11_STREAM=0 關閉）：沒有回傳值的狀態設定、Draw／Dispatch、查詢 Begin／End、緩衝更新與持久 Unmap，由 worker 把參數複製進環狀緩衝後
// 立刻回到客體，另一條宿主執行緒依序執行。UE 系每幀兩萬多次 D3D11 呼叫都在 RenderThread 上，33 號遠征隊每幀 32 ms 中有 18 ms 是這些服務，其他執行緒都在等它。
//
// 契約：
// - 只有 x64 的 worker 路徑、單一擁有者（一條客體執行緒＋一個立即內容）會排入；其他執行緒或內容照舊同步，先 drain。
// - 排入的方法對客體沒有輸出；留在擁有者上同步的方法分兩種：不依賴佇列內容的（GetDesc、AddRef、裝置建立）不必等；其他 D3D11 方法在取鎖之前先 drain，對客體可觀察的狀態順序不變。
// - 最後一次 Release 也排入：佇列裡可能還有對該物件的參照；客體已放棄所有參照，回傳值固定是 0。裝置、內容與交換鏈不收。
// - 查詢：Begin／End 排入後，GetData 看到尚未處理就回 S_FALSE（規格允許，客體本來就要輪詢），不必等。
// - 持久 Unmap 的上傳在串流執行緒讀客體區塊：同一資源的下一次 Map 要等它處理完，客體才能再寫。
// - 緩衝更新的來源資料在入列時複製（客體可以立刻改寫來源）；只收持久映射不存在的資源，其他走同步路徑。
// - 槽內是合成的 x64 呼叫框架，指標參數改指向副本（放不下時放進共用區）；空指標保持空指標。放不下或讀取參數故障時不排入，drain 後走同步路徑，故障落在原呼叫點。
// - 鎖序與 worker 相同（映射共用 → 圖形）。drain 不可在持任一把鎖時呼叫：寫者已設旗標時串流執行緒進不了共用鎖，而寫者又在等持有者。
// - 全停路徑不取映射鎖就改區域表：全部 worker 停止後（d3d11_stream_quiesced）暫停串流執行緒，等它離開目前的命令；不等佇列清空，否則每次全停都要多等整段積壓。
//   完整服務若是 D3D11（invoke_d3d11 的非本地入口）才放行並等到清空。worker 或協調服務再次進入代表客體已恢復，就解除暫停。
// - 串流執行緒沒有退路可交回協調者：擁有者只認領裝置未開多執行緒保護的立即內容，SetMultithreadProtected、Enter 與內容銷毀都走完整服務，會清除擁有者。
// - 例外只保存第一個，之後的命令丟棄；由下一個完整服務邊界重新拋出。
namespace detail {const WindowsServiceDescriptor* runtime_stub_descriptor(GuestAddress stub_base,GuestAddress address) noexcept;std::size_t stub_service_count() noexcept;}
enum class D3D11StreamClass:std::uint8_t {Other,Sync,NoDrain,Release,Map,GetData,GetTargets,Query,Unmap,Update,Copy,Scalar,Shader,Constants,Pointers,VertexBuffers,Viewports,Scissors,Blend,Uavs,Targets,TargetsUavs,Clear,ClearDepth,Present};
// 目前這條宿主執行緒是串流執行緒（Present 的處理程式不能讓客體執行緒等待，也不是客體執行緒）。
thread_local bool d3d11_on_stream_thread=false;
// 延遲內容（ID3D11DeviceContext，CreateDeferredContext 建立）的登錄表：延遲內容只錄製自己的命令清單，處理程式只動該內容的繫結與
// 命令（裝置層資料在圖形鎖下存取），與立即內容串流中尚未處理的命令沒有先後關係——D3D11 物件底下的資源身分只在建立時指定，
// 內容更新的順序由 ExecuteCommandList 實際執行時決定。串流入口認得它之後不必先等立即內容的佇列清空（Control 的多條錄製
// 執行緒原本每幀約 70 次、合計約 7 ms 等在這裡）。無鎖讀取：建立時加入、最後一次釋放時移除；表滿或用其他介面指標呼叫時
// 查不到，沿用原本的清空。X64ARM_D3D11_STREAM_DEFERRED_NO_DRAIN=0 關閉（同成品對照）。
struct D3D11DeferredContexts {
    std::array<std::atomic<std::uint64_t>,64> items{};
    bool add(std::uint64_t pointer) noexcept {
        if(!pointer || contains(pointer))return pointer!=0;
        for(auto& item:items){std::uint64_t empty=0;if(item.compare_exchange_strong(empty,pointer,std::memory_order_acq_rel))return true;}
        return false;
    }
    void remove(std::uint64_t pointer) noexcept {
        if(pointer)for(auto& item:items){auto expected=pointer;(void)item.compare_exchange_strong(expected,0,std::memory_order_acq_rel);}
    }
    bool contains(std::uint64_t pointer) const noexcept {
        if(!pointer)return false;
        for(const auto& item:items)if(item.load(std::memory_order_acquire)==pointer)return true;
        return false;
    }
};
D3D11DeferredContexts& d3d11_deferred_contexts() noexcept {static D3D11DeferredContexts value;return value;}
bool d3d11_deferred_no_drain(std::uint64_t pointer) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_STREAM_DEFERRED_NO_DRAIN");return !value || std::string_view(value)!="0";}();
    return enabled && d3d11_deferred_contexts().contains(pointer);
}
struct D3D11CommandStream;
void d3d11_stream_resident_detach(const D3D11CommandStream*) noexcept;
// 持久映射前端路徑的對應表（擁有者私有）：固定 16384 格開放定址（乘法雜湊取高 shift 位元、線性探查），核心常駐入口（resident_d3d11_arm64.inc 類別 6／7）
// 直接查表，格式與位移固定（下方 static_assert），格數由描述元提供。只收探查距離在 probe_limit 內的位置，核心入口查 probe_limit 格找不到就交回服務端；
// 刪除以後移補位，不留墓碑。表太滿時不收，該資源每次都走完整路徑（計入 refused）：《崛起》地熱谷的持久映射資源超過 1024 格版本的上限時
// 2 vCPU 46→35 FPS，所以容量要遠大於遊戲同時存在的動態資源數。
// pending：之後的 Map 要等這個序號處理完（同資源排在環裡的 Unmap／Update／Copy，與 stream.pending 同步寫入；pending 表清除時保留，只會多一次保守的慢路徑）。
struct D3D11FrontMapTable {
    static constexpr std::size_t capacity=16384,probe_limit=16,shift=50;
    static constexpr std::uint64_t multiplier=UINT64_C(0x9e3779b97f4a7c15);
    struct Entry {std::uint64_t key{},pointer{};std::uint32_t size{},mapped{},row{},depth{};std::uint64_t pending{};std::array<std::uint8_t,24> reserved{};};
    ZeroedArray<Entry> entries=make_zeroed_array<Entry>(capacity);
    std::size_t used{};
    // 已佔用的鍵：插入／刪除只在服務端（核心常駐入口只查表並改 mapped），走訪時只看這些鍵，不必掃 16384 格
    // （完整服務同步每次都要走訪；原本每次掃整張表，Ice Storm 的主執行緒七成時間耗在這裡）。
    std::vector<std::uint64_t> keys;
    std::uint64_t refused{};
    static std::size_t home(std::uint64_t key) noexcept {return static_cast<std::size_t>((key*multiplier)>>shift);}
    Entry* find(std::uint64_t key) noexcept {
        if(!key)return nullptr;
        for(std::size_t n=0,i=home(key);n<capacity;++n,i=(i+1)&(capacity-1)){auto& e=entries[i];if(e.key==key)return &e;if(!e.key)return nullptr;}
        return nullptr;
    }
    Entry* insert(std::uint64_t key) noexcept {
        if(auto* e=find(key))return e;
        if(!key || used>=capacity*3/4){++refused;return nullptr;}
        for(std::size_t n=0,i=home(key);n<probe_limit;++n,i=(i+1)&(capacity-1)){auto& e=entries[i];if(!e.key){e=Entry{};e.key=key;++used;keys.push_back(key);return &e;}}
        ++refused;return nullptr;
    }
    void erase(Entry* e) noexcept {
        if(const auto found=std::find(keys.begin(),keys.end(),e->key);found!=keys.end()){*found=keys.back();keys.pop_back();}
        auto i=static_cast<std::size_t>(e-entries.get());entries[i]=Entry{};--used;
        for(auto j=(i+1)&(capacity-1);entries[j].key;j=(j+1)&(capacity-1)){
            const auto k=home(entries[j].key);
            // k 在 (i, j] 之間（環狀）時 j 留在原位；否則移到 i 補洞。
            if(i<=j?(i<k && k<=j):(i<k || k<=j))continue;
            entries[i]=entries[j];entries[j]=Entry{};i=j;
        }
    }
    void clear() noexcept {if(used)for(std::size_t i=0;i<capacity;++i)entries[i]=Entry{};used=0;keys.clear();}
    // f 不可增刪鍵（只改欄位）。
    template<class F> void for_each(F&& f){for(std::size_t k=0;k<keys.size();++k)if(auto* const e=find(keys[k]))f(*e);}
};
static_assert(sizeof(D3D11FrontMapTable::Entry)==64 && offsetof(D3D11FrontMapTable::Entry,pointer)==8 && offsetof(D3D11FrontMapTable::Entry,size)==16 &&
              offsetof(D3D11FrontMapTable::Entry,mapped)==20 && offsetof(D3D11FrontMapTable::Entry,row)==24 && offsetof(D3D11FrontMapTable::Entry,depth)==28 &&
              offsetof(D3D11FrontMapTable::Entry,pending)==32 && (UINT64_C(1)<<(64-D3D11FrontMapTable::shift))==D3D11FrontMapTable::capacity);
struct D3D11CommandStream {
    // 環要裝得下一整幀（UE 系每幀兩萬多次）：爆發時客體才不會被壓到和串流執行緒同速。頁面用到才配置。
    static constexpr std::size_t slot_bytes=256,slot_capacity=32768,mapped_bytes=slot_capacity*slot_bytes;
    const std::size_t slots=[] {
        // X64ARM_D3D11_STREAM_SLOTS=<2 的次方>：對照環的大小。
        const auto* value=std::getenv("X64ARM_D3D11_STREAM_SLOTS");const auto parsed=value?std::strtoull(value,nullptr,10):0;
        return parsed>=1024 && parsed<=slot_capacity && !(parsed&(parsed-1))?static_cast<std::size_t>(parsed):std::size_t{8192};
    }();
    static constexpr std::size_t arena_bytes=std::size_t{4}<<20,arena_item_limit=std::size_t{1}<<20;
    struct Entry {const WindowsServiceDescriptor* service{};std::uint64_t rip{},rcx{},rdx{},r8{},r9{},rsp{},arena_end{},snapshot_at{UINT64_MAX},snapshot_end{};std::uint32_t snapshot_size{};std::array<std::uint8_t,4> xmm3{};bool present{};};
    // 擁有者私有的客體頁快取：排入不取映射鎖（否則每次撞到寫者都要等）。世代是 native_borrow_generation，所有映射、權限與 backing 變更之前都會遞增。
    // 只讀客體正在傳給這次呼叫的頁；讀取途中被別的執行緒解除映射屬於客體自身的競爭。
    struct Page {std::uint64_t page{UINT64_MAX},generation{};const std::uint8_t* host{};};
    // 建立後不變，或很少改變。
    std::shared_ptr<MemoryBacking> backing,arena;std::uint64_t guest_base{},arena_base{};std::uint8_t* host_base{},*arena_host{};
    std::size_t service_count=runtime_service_descriptors().size();
    ZeroedArray<std::atomic<std::uint32_t>> drains_by_service=make_zeroed_array<std::atomic<std::uint32_t>>(service_count);
    pthread_t thread{};
    std::exception_ptr failure;
    alignas(128) std::atomic<std::uint64_t> context{};
    std::atomic<std::uint64_t> owner{}; // 只在持映射鎖的認領與完整服務時改變。
    std::atomic<bool> failed{},stopping{},started{};
    // 延遲內容的次要命令環（見 D3D11DeferredStreams）。side_pending：該內容的 Identity::side_commands 有待併入的命令（圖形鎖內寫入）。
    bool secondary{};std::atomic<std::uint32_t> side_pending{};
    // 共用生產者模式（見 d3d11_stream_entry）：shared 之後 owner 兼作生產端的鎖（0＝沒有人在排入）。share_request 由非擁有者依呼叫頻率提出，
    // 只在安全點生效（擁有者自己在 C++ 入口，或擁有者已被完整服務清除後的重新認領）。
    std::atomic<bool> shared{},share_request{};
    std::atomic<std::uint64_t> foreign_calls{},foreign_head{},shared_contended{};std::uint64_t shared_entries{};
    // 生產端的鎖保護：連續由同一執行緒排入的次數，達到 shared_solo_limit 就改回固定擁有者；每改回一次門檻加倍，不在兩種模式間反覆切換。
    std::uint64_t shared_last{},shared_solo{},shared_solo_limit{},shared_solo_most{},shared_switches{};std::atomic<std::uint64_t> shared_leaves{};
    // 擁有者。
    alignas(128) std::atomic<std::uint64_t> head{}; // 發布的序號。
    std::uint64_t cached_tail{},arena_head{},page_generation{},present_sequence{};
    std::unordered_map<std::uint64_t,std::uint64_t> pending; // 物件 → 需要處理完的序號（查詢的 Begin／End、持久 Unmap）。
    std::unordered_map<std::uint64_t,std::uint32_t> update_widths; // 可排入更新的緩衝大小；update_epoch 改變時清空。
    std::uint64_t update_epoch_seen{};
    std::array<std::uint64_t,8> shadow_targets{};std::uint64_t shadow_depth{};bool shadow_valid{}; // 最後排入的 OMSetRenderTargets，OMGetRenderTargets 不必等佇列。
    // 常數緩衝只快取已排入的完整綁定（普通 SetConstantBuffers 將子範圍復原）。同步命令可能更動綁定，由世代通知擁有者失效。
    struct ConstantBindings {std::array<std::uint64_t,14> values{};std::uint32_t valid{};};
    std::array<ConstantBindings,6> constant_bindings;
    std::uint64_t constant_epoch_seen{};
    std::atomic<std::uint64_t> constant_epoch{},constant_skips{};
    // 持久映射的前端路徑（X64ARM_D3D11_STREAM_FRONT_MAP=0 關閉）：WRITE_DISCARD 的 Map 直接回傳同一塊客體區塊，Unmap 當場把內容複製進快照區再排入，
    // 串流執行緒不必讀客體記憶體，下一次 Map 也不必等上傳完成。對應狀態只記在這張擁有者私有表；完整服務清除擁有者前轉回 subresource_maps。
    D3D11FrontMapTable front_maps;std::uint64_t front_epoch_seen{},snapshot_head{},front_owner{},front_context{};
    // 擁有者快取的 snapshot_tail：snapshot_tail 與 tail 同一條快取線、串流執行緒每筆都寫，每次 Unmap 都去讀會讓兩邊來回搶線
    //（地熱谷 2 vCPU 核心入口版每個繪製的重播從約 2.1 µs 變成 4.2 µs）。舊值只會算出較少的可用空間，不夠時才重讀。
    std::uint64_t snapshot_cached_tail{};
    // 共用生產者模式下處理程式不能直接改前端對應表（表只在生產端的鎖內存取）：候選先放這裡，下一次 Map 入口持鎖時加入。與 front_dropped 同一把鎖。
    struct FrontAdded {std::uint64_t key{},pointer{};std::uint32_t size{},row{},depth{};};
    std::vector<FrontAdded> front_added;
    std::mutex front_dropped_mutex;std::vector<std::uint64_t> front_dropped; // 持久映射被撤銷或銷毀的資源，擁有者下一次 Map 時移除。
    static constexpr std::size_t snapshot_bytes=std::size_t{16}<<20,snapshot_item_limit=std::size_t{1}<<20;
    std::unique_ptr<std::uint8_t[]> snapshot;
    std::atomic<std::uint64_t> front_maps_taken{},front_unmaps_taken{};
    std::atomic<std::uint64_t> full_enqueues{}; // 全停中由協調者代擁有者排入（d3d11_stream_full_enqueue）
    std::array<Page,256> pages{};
    std::atomic<std::uint64_t> enqueued{},rejected{},drain_waits{},drain_ns{},full_waits{},full_ns{},locked_enqueues{};
    // 串流執行緒。
    alignas(128) std::atomic<std::uint64_t> tail{}; // 完成的序號。
    std::atomic<std::uint64_t> arena_tail{},snapshot_tail{},paused_ns{},idle_ns{},present_ready_ns{},present_wait_ns{},draw_waits{},draw_wait_ns{},draw_expansions{};
    alignas(128) std::atomic<std::uint32_t> sleeping{};
    alignas(128) std::atomic<std::uint32_t> busy{};  // 串流執行緒正在處理命令（Dekker，配對 paused）。
    alignas(128) std::atomic<std::uint32_t> paused{};
    alignas(128) std::atomic<std::uint64_t> update_epoch{}; // 物件銷毀與協調者路徑的方法會遞增。
    alignas(128) std::atomic<std::uint64_t> front_epoch{}; // 持久映射被撤銷或帶持久映射的資源銷毀時遞增；擁有者看到改變就清空 front_maps 中未對應的項目。
    std::atomic<std::uint64_t> pauses{},pause_ns{};
    // 交給命令執行緒的呈現：串流執行緒累計投遞數，命令執行緒做完才遞增完成數。
    alignas(128) std::uint64_t presents_posted{};
    std::shared_ptr<NativeOpenGlContext> present_producer;
    std::uint64_t draw_stall_ticket{}; // 上次等候逾時的繪製快取序號，只由串流執行緒使用。
    std::weak_ptr<Identity> draw_context;std::uint64_t draw_context_pointer{}; // 上次繪製的立即內容（見 d3d11_stream_prepare_draw），只由串流執行緒使用。
    std::shared_ptr<std::atomic<std::uint64_t>> presents_done{std::make_shared<std::atomic<std::uint64_t>>(0)};
    // 獨立呈現執行緒的 Present：環只有單一生產者，放進這個信箱。串流執行緒處理完序號 after 之前的命令就執行它，順序與排入環相同；最多一筆。
    alignas(128) std::atomic<std::uint32_t> foreign_ready{};
    Entry foreign{};std::uint64_t foreign_after{};
    alignas(128) std::atomic<std::uint64_t> foreign_presents{};
    std::uint64_t foreign_presents_seen{}; // 擁有者私有：呈現會解除 back buffer 綁定，影子要失效。
    // 每個程序都會建立命令環，只有用到 D3D11 的程序才寫入；零頁延後配置，並只配置實際的格數。
    // 每格的欄位（含 snapshot_at）都由生產端在發布前寫入，串流執行緒只讀已發布的格。
    ZeroedArray<Entry> entries=make_zeroed_array<Entry>(slots);
    ~D3D11CommandStream(){
        d3d11_stream_resident_detach(this);
        if(!started.load(std::memory_order_relaxed))return;
        stopping.store(true,std::memory_order_seq_cst);
        paused.store(0,std::memory_order_seq_cst);paused.notify_all();
        sleeping.store(0,std::memory_order_seq_cst);sleeping.notify_all();
        pthread_join(thread,nullptr);
    }
};
// 核心的 D3D11 命令串流純量方法入口（resident_d3d11_arm64.inc）讀取的描述元：位移與組語約定一致，建立串流時填寫，銷毀時停用。
// 定義在不參與 LTO 的 resident_d3d11_descriptor.cpp；新核心另有弱定義（只給沒有服務端的核心測試），連結後核心組語與服務共用同一份。
// X64ARM_D3D11_STREAM_RESIDENT=0 關閉（stub 不標記、描述元不啟用）。
struct ResidentD3D11StreamDescriptor {
    std::uint64_t enabled{};const void* context{};const void* owner{};std::uint64_t gs_offset{};const void* failed{};const void* paused{};
    void* head{};const void* cached_tail{};std::uint64_t slots{};void* entries{};std::uint64_t entry_size{};void* host_base{};std::uint64_t guest_base{};
    const void* arena_head{};const void* snapshot_head{};const void* descriptors{};std::uint64_t descriptor_size{},arguments_offset{},stub_begin{};
    const void* sleeping{};void (*wake)() noexcept{};void* enqueued{};std::uint64_t permissions_offset{};
    std::uint64_t entries_seen{},direct_enqueues{},registered{}; // 核心入口的診斷計數（184、192；併發時為近似值）與核心登錄入口的 stub 數（200）
    std::uint64_t relaxed_publish{}; // 208：串流執行緒以輪詢等待時，入口不必以 seq_cst 讀 sleeping
    const std::uint8_t* classes{};std::uint64_t constant_dedup{};const void* constant_epoch{};const void* constant_epoch_seen{};void* constant_bindings{}; // 216～248
    std::uint64_t requests[8]{}; // 256：入口登錄請求槽（核心協調者取出）
    void* constant_skips{};       // 320
    // 328 起：持久映射前端路徑（類別 6 Map、7 Unmap）。
    void* front_entries{};std::uint64_t front_multiplier{};const void* front_epoch{};const void* front_epoch_seen{};const void* tail{}; // 328～360
    void* snapshot{};const void* snapshot_tail{};std::uint64_t snapshot_bytes{},snapshot_item_limit{};void* front_maps_taken{};void* front_unmaps_taken{}; // 368～408
    std::uint64_t kernel_features{}; // 416：核心協調者寫入的能力（bit 0：支援類別 6／7）；舊核心不寫，服務端就不把 Map／Unmap 交給核心入口。
    std::uint64_t front_shift{},front_mask{}; // 424、432：前端映射表的雜湊位移（64−log2 格數）與索引遮罩
    void* snapshot_cached_tail{}; // 440：擁有者快取的 snapshot_tail（不夠時才讀 376 的真正位置並更新）
};
static_assert(offsetof(ResidentD3D11StreamDescriptor,gs_offset)==24 && offsetof(ResidentD3D11StreamDescriptor,head)==48 &&
              offsetof(ResidentD3D11StreamDescriptor,slots)==64 && offsetof(ResidentD3D11StreamDescriptor,guest_base)==96 &&
              offsetof(ResidentD3D11StreamDescriptor,descriptors)==120 && offsetof(ResidentD3D11StreamDescriptor,stub_begin)==144 &&
              offsetof(ResidentD3D11StreamDescriptor,wake)==160 && offsetof(ResidentD3D11StreamDescriptor,permissions_offset)==176 &&
              offsetof(ResidentD3D11StreamDescriptor,entries_seen)==184 && offsetof(ResidentD3D11StreamDescriptor,direct_enqueues)==192 &&
              offsetof(ResidentD3D11StreamDescriptor,relaxed_publish)==208 && offsetof(ResidentD3D11StreamDescriptor,classes)==216 &&
              offsetof(ResidentD3D11StreamDescriptor,constant_bindings)==248 && offsetof(ResidentD3D11StreamDescriptor,requests)==256 &&
              offsetof(ResidentD3D11StreamDescriptor,constant_skips)==320 && offsetof(ResidentD3D11StreamDescriptor,front_entries)==328 &&
              offsetof(ResidentD3D11StreamDescriptor,tail)==360 && offsetof(ResidentD3D11StreamDescriptor,snapshot)==368 &&
              offsetof(ResidentD3D11StreamDescriptor,front_unmaps_taken)==408 && offsetof(ResidentD3D11StreamDescriptor,kernel_features)==416 &&
              offsetof(ResidentD3D11StreamDescriptor,front_mask)==432 && offsetof(ResidentD3D11StreamDescriptor,snapshot_cached_tail)==440 &&
              sizeof(ResidentD3D11StreamDescriptor)<=512);
static_assert(offsetof(D3D11CommandStream::Entry,service)==0 && offsetof(D3D11CommandStream::Entry,rip)==8 && offsetof(D3D11CommandStream::Entry,rcx)==16 &&
              offsetof(D3D11CommandStream::Entry,r9)==40 && offsetof(D3D11CommandStream::Entry,rsp)==48 && offsetof(D3D11CommandStream::Entry,arena_end)==56 &&
              offsetof(D3D11CommandStream::Entry,snapshot_at)==64 && offsetof(D3D11CommandStream::Entry,snapshot_end)==72 && offsetof(D3D11CommandStream::Entry,snapshot_size)==80 &&
              offsetof(D3D11CommandStream::Entry,present)==88);
static_assert(sizeof(D3D11CommandStream::ConstantBindings)==120 && offsetof(D3D11CommandStream::ConstantBindings,valid)==112);
static_assert(D3D11CommandStream::slot_bytes==256 && sizeof(std::atomic<std::uint64_t>)==8 && sizeof(std::atomic<std::uint32_t>)==4 && sizeof(std::atomic<bool>)==1);
extern "C" { extern std::uint8_t x64arm_resident_d3d11_stream[512]; } // resident_d3d11_descriptor.cpp（不參與 LTO）
std::atomic<D3D11CommandStream*> d3d11_resident_stream{};
extern "C" void x64arm_d3d11_stream_resident_wake() noexcept {
    if(auto* stream=d3d11_resident_stream.load(std::memory_order_acquire)){stream->sleeping.store(0,std::memory_order_seq_cst);stream->sleeping.notify_one();}
}
ResidentD3D11StreamDescriptor& d3d11_resident_descriptor() noexcept {return *reinterpret_cast<ResidentD3D11StreamDescriptor*>(x64arm_resident_d3d11_stream);}
void d3d11_stream_resident_detach(const D3D11CommandStream* stream) noexcept {
    if(d3d11_resident_stream.load(std::memory_order_acquire)!=stream)return;
    if(std::getenv("X64ARM_TRACE_GRAPHICS_STATS"))
        std::fprintf(stderr,"[d3d11_stream_resident] registered=%llu entries=%llu direct=%llu\n",static_cast<unsigned long long>(d3d11_resident_descriptor().registered),
            static_cast<unsigned long long>(d3d11_resident_descriptor().entries_seen),static_cast<unsigned long long>(d3d11_resident_descriptor().direct_enqueues));
    std::atomic_ref(d3d11_resident_descriptor().enabled).store(0,std::memory_order_seq_cst);
    d3d11_resident_stream.store(nullptr,std::memory_order_release);
}
// C++ 排入了有常駐入口的純量方法（入口尚未登錄）：把 stub RIP 放進描述元 256 起的 8 個請求槽，核心協調者取回信箱事件後登錄入口。
// 每個 stub 只請求一次；槽滿時清除標記，下次再請求。
// 送出請求的這次 worker 服務改回報 CompletedResolve（d3d11_resident_request_pending），核心隨即 poke 協調者處理；否則要等下一次協調者事件。
thread_local bool d3d11_resident_request_pending=false;
void d3d11_stream_resident_request(std::size_t runtime_index,std::uint64_t rip) noexcept {
    static std::vector<std::atomic<std::uint8_t>> requested(runtime_service_descriptors().size());
    if(runtime_index>=requested.size() || requested[runtime_index].exchange(1,std::memory_order_relaxed))return;
    auto* slots=reinterpret_cast<std::uint64_t*>(x64arm_resident_d3d11_stream+256);
    for(unsigned i=0;i<8;++i){std::uint64_t expected=0;
        if(std::atomic_ref<std::uint64_t>(slots[i]).compare_exchange_strong(expected,rip,std::memory_order_acq_rel)){d3d11_resident_request_pending=true;return;}}
    requested[runtime_index].store(0,std::memory_order_relaxed);
}
bool d3d11_stream_resident_enabled() noexcept {
    static const bool enabled=[] {
        const auto* value=std::getenv("X64ARM_D3D11_STREAM_RESIDENT");const auto* stream=std::getenv("X64ARM_D3D11_STREAM");
        return (!value || std::string_view(value)!="0") && (!stream || std::string_view(stream)!="0");
    }();
    return enabled;
}
// 立即內容的 Flush 只要求把先前的命令送出，沒有輸出，也不保證 GPU 完成：依序排入，不必等整條佇列重播完才返回客體
// （每幀呼叫一次的程式，繪圖執行緒原本停在這裡，GPU 也跟著沒有下一幀的工作）。X64ARM_D3D11_STREAM_FLUSH=0 關閉。
bool d3d11_stream_flush_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_STREAM_FLUSH");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// 例外：程序還有存活的共用貼圖時，Flush 返回前用到它的 GPU 工作必須完成（處理程式的 flush_explicit，消費端只靠這裡同步），照舊走同步路徑。
bool d3d11_stream_flush_waits(const WindowsServiceDescriptor& service) noexcept {
    return service.arguments==1 && service.symbol=="Flush" && d3d11_shared_handles_live().load(std::memory_order_acquire);
}
namespace {
D3D11StreamClass d3d11_stream_class(std::string_view symbol) noexcept {
    constexpr std::string_view scalar[]{"IASetIndexBuffer","IASetInputLayout","IASetPrimitiveTopology","RSSetState","OMSetDepthStencilState","GenerateMips",
        "Draw","DrawIndexed","DrawInstanced","DrawIndexedInstanced","DrawInstancedIndirect","DrawIndexedInstancedIndirect","Dispatch","DispatchIndirect",
        // 只帶物件指標與純量、沒有回傳值：Fire Strike 每幀數十次，原本每次都等佇列清空（一輪約 4.8 萬次排空）。
        "DiscardView","DiscardResource","CopyStructureCount"};
    if(std::find(std::begin(scalar),std::end(scalar),symbol)!=std::end(scalar))return D3D11StreamClass::Scalar;
    if(symbol=="Flush" && d3d11_stream_flush_enabled())return D3D11StreamClass::Scalar;
    if(symbol=="Begin" || symbol=="End")return D3D11StreamClass::Query;
    if(symbol=="Present")return D3D11StreamClass::Present;
    if(symbol=="GetData")return D3D11StreamClass::GetData;
    if(symbol=="OMGetRenderTargets")return D3D11StreamClass::GetTargets;
    if(symbol=="Map")return D3D11StreamClass::Map;
    if(symbol=="Unmap")return D3D11StreamClass::Unmap;
    if(symbol=="UpdateSubresource")return D3D11StreamClass::Update;
    if(symbol=="CopyResource" || symbol=="CopySubresourceRegion")return D3D11StreamClass::Copy;
    if(symbol=="Release")return D3D11StreamClass::Release;
    if(symbol=="IASetVertexBuffers")return D3D11StreamClass::VertexBuffers;
    if(symbol=="RSSetViewports")return D3D11StreamClass::Viewports;
    if(symbol=="RSSetScissorRects")return D3D11StreamClass::Scissors;
    if(symbol=="OMSetBlendState")return D3D11StreamClass::Blend;
    if(symbol=="CSSetUnorderedAccessViews")return D3D11StreamClass::Uavs;
    if(symbol=="OMSetRenderTargets")return D3D11StreamClass::Targets;
    if(symbol=="OMSetRenderTargetsAndUnorderedAccessViews")return D3D11StreamClass::TargetsUavs;
    if(symbol=="ClearRenderTargetView" || symbol=="ClearUnorderedAccessViewUint" || symbol=="ClearUnorderedAccessViewFloat")return D3D11StreamClass::Clear;
    if(symbol=="ClearDepthStencilView")return D3D11StreamClass::ClearDepth;
    if(symbol.size()>2 && symbol[1]=='S' && std::string_view("VPGHDC").find(symbol[0])!=std::string_view::npos){
        const auto what=symbol.substr(2);
        if(what=="SetShader")return D3D11StreamClass::Shader;
        if(what=="SetConstantBuffers")return D3D11StreamClass::Constants;
        if(what=="SetShaderResources" || what=="SetSamplers")return D3D11StreamClass::Pointers;
    }
    // 只讀建立時就固定的描述或物件自己的欄位，與佇列裡的命令無關；裝置建立只新增物件。協調者路徑另依 d3d11_stream_needs_drain 判斷。
    constexpr std::string_view no_drain[]{"BufferGetDesc","Texture1DGetDesc","Texture3DGetDesc","GraphicsGetDesc","TextureGetDesc","GetResource","SetPrivateData","GetFullscreenState",
        "QueryVideoMemoryInfo","SetVideoMemoryReservation","AddRef","QueryInterface","GetDevice","GetParent","GetDesc","GetImmediateContext","CreateBuffer",
        "ResourceGetType", // 資源維度建立後不變（Control 每幀數次由錄製執行緒查詢）。
        // 交換鏈描述只由完整服務改變（重設大小、切換全螢幕，都先排空），排入的呈現不改它；有的程式每幀查詢，原本每次都等佇列清空。
        "SwapGetDesc","SwapGetDesc1","GetFullscreenDesc","GetHwnd"};
    if(display_identity::adapter_description_size(symbol,false) && display_identity::parallel_graphics_descriptions())return D3D11StreamClass::NoDrain;
    if(std::find(std::begin(no_drain),std::end(no_drain),symbol)!=std::end(no_drain))return D3D11StreamClass::NoDrain;
    // 其餘裝置建立方法（貼圖、檢視、著色器、輸入佈局、狀態、查詢）同樣只新增物件，初始資料直接寫進新資源、不經佇列；協調者本地路徑本來就不等
    //（見 d3d11_stream_coordinated）。原本在全停中執行時仍先排空整條佇列：命令執行緒停在管線編譯時，建立一個檢視就讓整個客體停住數百毫秒。
    // 帶串流輸出的幾何著色器要用私有著色器，仍排空。X64ARM_D3D11_CREATE_NO_DRAIN=0 恢復排空（對照用）。
    static const bool create_no_drain=[] {const auto* value=std::getenv("X64ARM_D3D11_CREATE_NO_DRAIN");return !value || std::string_view(value)!="0";}();
    if(symbol!="CreateGeometryShaderWithStreamOutput" && detail::d3d11_device_creation_service(symbol) &&
       (create_no_drain || d3d11_worker_create_service(symbol)))return D3D11StreamClass::NoDrain;
    // 著色器反射物件的查詢只讀解析好的 DXBC 反射資料，與裝置內容的佇列無關（載入期間每秒上萬次）。
    if(symbol.starts_with("Reflect"))return D3D11StreamClass::NoDrain;
    return D3D11StreamClass::Sync;
}
// Map 是否帶 D3D11_MAP_FLAG_DO_NOT_WAIT 且為 READ／WRITE／READ_WRITE：這種呼叫不等同一資源排隊中的命令，由處理程式在 GPU 仍存取時
// 回 DXGI_ERROR_WAS_STILL_DRAWING。旗標在 [rsp+40]；worker 上持映射共用鎖讀取，協調者（擁有者停在這次服務）直接讀。
bool d3d11_map_do_not_wait(const GuestState& state,GuestMemory& memory,const bool lock) noexcept {
    const auto type=static_cast<std::uint32_t>(state.reg(Gpr::R9));
    if(type<1 || type>3)return false;
    try{
        std::optional<std::shared_lock<detail::ParallelMappingLock>> guard;
        if(lock)guard.emplace(detail::parallel_mapping_mutex());
        return (static_cast<std::uint32_t>(memory.load(GuestAddress{state.reg(Gpr::Rsp)+40},32))&0x100000U)!=0;
    }catch(...){return false;}
}
// 依 stub 索引查表：D3D11 以外的服務不受串流影響，不必每次比對名稱。
const std::vector<D3D11StreamClass>& d3d11_stream_classes(){
    static const std::vector<D3D11StreamClass> table=[]{
        const auto descriptors=runtime_service_descriptors();std::vector<D3D11StreamClass> result(descriptors.size(),D3D11StreamClass::Other);
        for(std::size_t i=0;i<descriptors.size();++i)if(descriptors[i].family=="internal-d3d11")result[i]=d3d11_stream_class(descriptors[i].symbol);
        return result;
    }();
    return table;
}
}
// 核心常駐入口的 stub 類別表（resident_d3d11_arm64.inc）：低 4 位元 1 純量、2 Shader、3 指標陣列、4 常數緩衝綁定（高 4 位元是 stage）、
// 5 IASetVertexBuffers；0 不走常駐入口。
// 客體 vCPU 數（建立串流時設定）：Map／Unmap 常駐入口的預設值依它決定。
std::atomic<unsigned>& d3d11_stream_guest_processors() noexcept {static std::atomic<unsigned> value{};return value;}
// 類別表是否含 Map／Unmap（6／7）：只看前端路徑與明確關閉；實際是否登錄常駐入口由 d3d11_stream_resident_map_active 決定。
bool d3d11_stream_resident_map_enabled() noexcept {
    static const bool enabled=[] {
        const auto* front=std::getenv("X64ARM_D3D11_STREAM_FRONT_MAP");const auto* value=std::getenv("X64ARM_D3D11_STREAM_RESIDENT_MAP");
        return (!front || std::string_view(front)!="0") && !(value && std::string_view(value)=="0");}();
    return enabled;
}
// Map(WRITE_DISCARD)／Unmap 留在轉譯碼內完成（核心類別 6／7）。微量測每次呼叫快約 4 倍。2026-11-11《古墓奇兵：崛起》地熱谷
//（中畫質 720p、每款程式獨立快取）：4 vCPU 50.1 → 67.7 FPS（中位 18.8 → 13.7 ms、P99 41.0 → 28.5 ms）；2 vCPU 50.4 → 47.7／47.8
//（變慢：vCPU 少於可執行客體執行緒時，服務離開點兼任排程點，渲染執行緒每幀少約 1.1 萬次離開後其他執行緒要等時間片輪替）。
// 3 vCPU 持平（58.2 對 58.0，敘利亞 77.2 對 71.3）。4 vCPU 重複兩輪 67.7／67.1，預設同日各輪 50.1～60.3。
// 預設在客體 vCPU 數 ≥ 4 時開啟；X64ARM_D3D11_STREAM_RESIDENT_MAP=1 一律開啟、=0 一律關閉。
bool d3d11_stream_resident_map_active() noexcept {
    if(!d3d11_stream_resident_map_enabled())return false;
    static const int forced=[] {const auto* value=std::getenv("X64ARM_D3D11_STREAM_RESIDENT_MAP");return value && std::string_view(value)=="1"?1:0;}();
    return forced || d3d11_stream_guest_processors().load(std::memory_order_relaxed)>=4;
}
const std::vector<std::uint8_t>& d3d11_stream_resident_classes(){
    static const std::vector<std::uint8_t> table=[]{
        const auto descriptors=runtime_service_descriptors();std::vector<std::uint8_t> result(descriptors.size());
        for(std::size_t i=0;i<descriptors.size();++i){
            if(descriptors[i].family!="internal-d3d11")continue;
            switch(d3d11_stream_classes()[i]){
            // CopyStructureCount 要登記目的緩衝的待處理序號（見 d3d11_stream_enqueue）、Flush 要先看有沒有共用控制代碼，不走核心入口直接排入。
            case D3D11StreamClass::Scalar:if(descriptors[i].arguments<=6 && descriptors[i].symbol!="CopyStructureCount" && descriptors[i].symbol!="Flush")result[i]=1;break;
            case D3D11StreamClass::Shader:if(descriptors[i].arguments==4)result[i]=2;break;
            case D3D11StreamClass::Pointers:if(descriptors[i].arguments==4)result[i]=3;break;
            case D3D11StreamClass::VertexBuffers:if(descriptors[i].arguments==6)result[i]=5;break;
            // 持久映射前端路徑的 Map(WRITE_DISCARD)／Unmap（X64ARM_D3D11_STREAM_RESIDENT_MAP=0 關閉，回到服務端的前端路徑）。
            case D3D11StreamClass::Map:if(descriptors[i].arguments==6 && d3d11_stream_resident_map_enabled())result[i]=6;break;
            case D3D11StreamClass::Unmap:if(descriptors[i].arguments==3 && d3d11_stream_resident_map_enabled())result[i]=7;break;
            case D3D11StreamClass::Constants:{
                const auto stage=d3d11_setter_method(descriptors[i]).stage;
                if(descriptors[i].arguments==4 && stage<6)result[i]=static_cast<std::uint8_t>(4U|(static_cast<unsigned>(stage)<<4U));break;}
            default:break;
            }
        }
        return result;
    }();
    return table;
}
// 核心常駐入口的資格（resident_clock_recipe 以配方值 4 標記）。
bool d3d11_stream_resident_scalar(std::size_t runtime_index) noexcept {
    if(!d3d11_stream_resident_enabled())return false;
    const auto& classes=d3d11_stream_resident_classes();
    if(runtime_index>=classes.size() || !classes[runtime_index])return false;
    // 類別 6／7 要核心入口認得：舊核心會把它們當成其他類別處理。
    return (classes[runtime_index]&15U)<6 || (d3d11_stream_resident_map_active() &&
        (std::atomic_ref(d3d11_resident_descriptor().kernel_features).load(std::memory_order_acquire)&1U));
}
namespace {
// 共用區配置（環狀，只有擁有者配置；串流執行緒處理完一筆就推進 arena_tail）。head==tail 代表空，所以不能剛好填滿。
std::optional<std::uint64_t> d3d11_stream_arena_alloc(D3D11CommandStream& stream,std::size_t bytes){
    bytes=(bytes+15)&~std::size_t{15};
    if(bytes>D3D11CommandStream::arena_item_limit)return std::nullopt;
    const auto head=stream.arena_head,tail=stream.arena_tail.load(std::memory_order_acquire);
    std::uint64_t at=head;
    if(head>=tail){
        if(D3D11CommandStream::arena_bytes-head<bytes){if(tail<=bytes)return std::nullopt;at=0;}
    }else if(tail-head<=bytes)return std::nullopt;
    stream.arena_head=at+bytes;
    return at;
}
// 快照區配置（規則同共用區，只存在宿主、客體看不到）。先用擁有者快取的 tail，不夠才重讀（見 snapshot_cached_tail）。
std::optional<std::uint64_t> d3d11_stream_snapshot_alloc(D3D11CommandStream& stream,std::size_t bytes){
    bytes=(bytes+15)&~std::size_t{15};
    const auto head=stream.snapshot_head;
    const auto place=[&](std::uint64_t tail)->std::optional<std::uint64_t>{
        std::uint64_t at=head;
        if(head>=tail){
            if(D3D11CommandStream::snapshot_bytes-head<bytes){if(tail<=bytes)return std::nullopt;at=0;}
        }else if(tail-head<=bytes)return std::nullopt;
        return at;
    };
    auto at=place(stream.snapshot_cached_tail);
    if(!at){stream.snapshot_cached_tail=stream.snapshot_tail.load(std::memory_order_acquire);at=place(stream.snapshot_cached_tail);}
    if(!at)return std::nullopt;
    stream.snapshot_head=*at+bytes;
    return at;
}
// 讀客體記憶體。locked=false 時只用頁快取，沒命中回傳 false，呼叫端取映射共用鎖後以 locked=true 重來（順便填快取；不能走原生視窗的頁用一般讀取，故障落在原呼叫點）。
bool d3d11_stream_read(D3D11CommandStream& stream,GuestMemory& memory,std::uint64_t address,void* output,std::size_t bytes,const bool locked){
    auto* destination=static_cast<std::uint8_t*>(output);
    constexpr std::uint64_t page_size=GuestMemory::guest_page_size;
    while(bytes){
        const auto page=address/page_size;const auto offset=address%page_size;const auto chunk=std::min<std::size_t>(bytes,page_size-offset);
        auto& entry=stream.pages[page%stream.pages.size()];
        if(entry.page!=page || entry.generation!=stream.page_generation){
            if(!locked)return false;
            const auto window=memory.native_window(GuestAddress{page*page_size},1);
            if(window.data && window.after>=page_size){entry.page=page;entry.generation=stream.page_generation;entry.host=window.data;}
            else{
                memory.read(GuestAddress{address},std::span<std::uint8_t>(destination,chunk));
                address+=chunk;destination+=chunk;bytes-=chunk;continue;
            }
        }
        std::memcpy(destination,entry.host+offset,chunk);
        address+=chunk;destination+=chunk;bytes-=chunk;
    }
    return true;
}
// 實驗（X64ARM_D3D11_STREAM_RELAXED_PUBLISH=1）：排入以 release 發布 head、relaxed 讀 sleeping，不做每筆 seq_cst 的 Dekker 往返
// （寫入後緊接讀取要等 head 的快取線從串流執行緒的核心搶回並對外可見）；串流執行緒閒置時改為 50 µs 輪詢，不會漏掉喚醒。
bool d3d11_stream_relaxed_publish() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_STREAM_RELAXED_PUBLISH");return value && std::string_view(value)=="1";}();
    return enabled;
}
// 貼圖 UpdateSubresource 要複製的位元組數（與 d3d11_graphics_handlers.inc 的檢查相同）；空區域、不合法或超過共用區單筆上限時回 0，交同步路徑處理。
// 有的程式每幀更新數張小貼圖，原本每次都要等整條佇列清空，繪製執行緒與重播執行緒因此輪流執行。
static std::size_t d3d11_stream_texture_update_bytes(const GraphicsResourceDesc& d,GuestMemory& memory,const WindowsCall& arg){
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto index=u32(2);if(!d.levels || index>=std::uint64_t{d.levels}*d.layers)return 0;
    const auto level=index%d.levels;
    const auto width=std::max(1U,d.width>>level),height=std::max(1U,d.height>>level),depth=std::max(1U,d.depth>>level);
    std::array<std::uint32_t,6> box{0,0,0,width,height,depth};
    if(arg(3))memory.read(GuestAddress{arg(3)},std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(box.data()),sizeof box));
    if(graphics_format_bc_family(d.format)){
        if(box[3]>width && box[3]<=((width+3U)&~3U))box[3]=width;
        if(box[4]>height && box[4]<=((height+3U)&~3U))box[4]=height;
    }
    if(box[0]>=box[3] || box[1]>=box[4] || box[2]>=box[5] || box[3]>width || box[4]>height || box[5]>depth)return 0;
    try{
        const auto pitch=graphics_format_pitch(d.format,box[3]-box[0],box[4]-box[1]);const auto slices=box[5]-box[2];
        const auto row=u32(5)?u32(5):pitch[1]==1?pitch[0]:0U,image=u32(6);
        if(!pitch[1] || row<pitch[0] || (slices>1 && image<std::uint64_t{row}*pitch[1]))return 0;
        const auto size=std::uint64_t{image}*(slices-1)+std::uint64_t{row}*(pitch[1]-1)+pitch[0];
        return size<=D3D11CommandStream::arena_item_limit?static_cast<std::size_t>(size):0;
    }catch(const std::invalid_argument&){return 0;}
}
enum class D3D11StreamQueued:std::uint8_t {Done,Miss,Reject};
// 把合成框架寫進槽內。沒有發布就沒有任何作用：Miss 由呼叫端持鎖重來，Reject（放不下、數量超限）走同步路徑重新讀取，故障落在原呼叫點。
D3D11StreamQueued d3d11_stream_enqueue(D3D11CommandStream& stream,GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service,const D3D11StreamClass kind,const std::size_t update_bytes,const bool locked,const bool x86=false){
    const auto head=stream.head.load(std::memory_order_relaxed);
    const auto index=head&(stream.slots-1);
    const auto slot=stream.guest_base+index*D3D11CommandStream::slot_bytes;
    auto* const host=stream.host_base+index*D3D11CommandStream::slot_bytes;
    // x64 框架：sp≡8 (mod 16)；[sp] 返回位址、[sp+8,+40) home space、sp+40 起第 5 個以後的參數（最多 5 個）；陣列接在後面。
    constexpr std::size_t stack_offset=48,arrays_offset=96,capacity=D3D11CommandStream::slot_bytes-arrays_offset;
    std::array<std::uint64_t,9> values{};
    if(service.arguments>values.size())return D3D11StreamQueued::Reject;
    const auto arena_mark=stream.arena_head;
    bool miss=false;std::size_t used=0;
    const auto sp=state.reg(Gpr::Rsp);
    std::uint64_t return_target=0;
    // PE32（stdcall）：[esp] 返回位址、[esp+4] 起依序是 this 與各參數，每個 4 bytes；指標陣列的元素也是 4 bytes。
    // 64 位元或結構傳值的參數占多格，不排入（走同步路徑）。
    const std::size_t pointer_bytes=x86?4:8;
    if(x86){
        if(service.wide_arguments || service.aggregate_arguments)return D3D11StreamQueued::Reject;
        std::array<std::uint32_t,10> raw{};
        if(!d3d11_stream_read(stream,memory,sp,raw.data(),4*(std::size_t{service.arguments}+1),locked))return D3D11StreamQueued::Miss;
        return_target=raw[0];for(unsigned i=0;i<service.arguments;++i)values[i]=raw[1+i];
    }else{
    values[0]=state.reg(Gpr::Rcx);values[1]=state.reg(Gpr::Rdx);values[2]=state.reg(Gpr::R8);values[3]=state.reg(Gpr::R9);
    if(!d3d11_stream_read(stream,memory,sp,&return_target,8,locked))return D3D11StreamQueued::Miss;
    if(service.arguments>4 && !d3d11_stream_read(stream,memory,sp+40,values.data()+4,std::size_t{service.arguments-4U}*8,locked))return D3D11StreamQueued::Miss;
    }
    // 排入成功或命中去重時直接返回客體：x64 只彈出返回位址，stdcall 另由被呼叫端彈出全部參數。
    const auto return_to_guest=[&]{state.rip=GuestAddress{return_target};state.reg(Gpr::Rax)=0;state.reg(Gpr::Rsp)=x86?sp+4+4*std::uint64_t{service.arguments}:sp+8;};
    // 來源非空時複製 bytes 位元組並把參數改指向副本；放不下槽位就放共用區。
    const auto copy=[&](unsigned which,std::size_t bytes){
        if(!values[which] || !bytes)return true;
        if(bytes<=capacity-used){
            if(!d3d11_stream_read(stream,memory,values[which],host+arrays_offset+used,bytes,locked)){miss=true;return false;}
            values[which]=slot+arrays_offset+used;used+=(bytes+7)&~std::size_t{7};used=std::min(used,capacity);
            return true;
        }
        const auto at=d3d11_stream_arena_alloc(stream,bytes);if(!at)return false;
        if(!d3d11_stream_read(stream,memory,values[which],stream.arena_host+*at,bytes,locked)){miss=true;return false;}
        values[which]=stream.arena_base+*at;
        return true;
    };
    const auto count=[&](unsigned which){return static_cast<std::uint32_t>(values[which]);};
    const auto failed=[&]{stream.arena_head=arena_mark;return miss?D3D11StreamQueued::Miss:D3D11StreamQueued::Reject;};
    switch(kind){
    case D3D11StreamClass::Scalar:case D3D11StreamClass::Query:case D3D11StreamClass::Unmap:case D3D11StreamClass::ClearDepth:case D3D11StreamClass::Release:case D3D11StreamClass::Present:break;
    case D3D11StreamClass::Shader:if(count(3))return D3D11StreamQueued::Reject;break; // ClassInstance 要核對 linkage，走同步。
    case D3D11StreamClass::Constants:{
        const auto first=count(1),n=count(2);
        if(first>14 || n>14-first || !copy(3,std::size_t{n}*pointer_bytes))return failed();
        static const bool enabled=[] {
            const auto* value=std::getenv("X64ARM_D3D11_STREAM_CONSTANT_DEDUP");return !value || std::string_view(value)!="0";
        }();
        if(!enabled)break;
        const auto epoch=stream.constant_epoch.load(std::memory_order_acquire);
        if(epoch!=stream.constant_epoch_seen){
            for(auto& stage:stream.constant_bindings)stage.valid=0;
            stream.constant_epoch_seen=epoch;
        }
        auto& stage=stream.constant_bindings[d3d11_setter_method(service).stage];
        const auto mask=((1U<<n)-1U)<<first;
        std::array<std::uint64_t,14> buffers{};
        // 這種命令只有一組最多 14 個指標的陣列，必定放在槽內的 arrays_offset。
        if(values[3] && n){
            if(x86){std::array<std::uint32_t,14> narrow{};std::memcpy(narrow.data(),host+arrays_offset,std::size_t{n}*4);std::copy_n(narrow.begin(),n,buffers.begin());}
            else std::memcpy(buffers.data(),host+arrays_offset,std::size_t{n}*8);
        }
        if((stage.valid&mask)==mask && std::equal(buffers.begin(),buffers.begin()+n,stage.values.begin()+first)){
            return_to_guest();
            stream.constant_skips.store(stream.constant_skips.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
            return D3D11StreamQueued::Done;
        }
        std::copy_n(buffers.begin(),n,stage.values.begin()+first);stage.valid|=mask;
        break;}
    case D3D11StreamClass::Pointers:if(count(2)>128 || !copy(3,std::size_t{count(2)}*pointer_bytes))return failed();break;
    case D3D11StreamClass::VertexBuffers:{
        const auto n=std::size_t{count(2)};if(n>32 || !copy(3,n*pointer_bytes) || !copy(4,n*4) || !copy(5,n*4))return failed();break;}
    case D3D11StreamClass::Viewports:if(count(1)>16 || !copy(2,std::size_t{count(1)}*24))return failed();break;
    case D3D11StreamClass::Scissors:if(count(1)>16 || !copy(2,std::size_t{count(1)}*16))return failed();break;
    case D3D11StreamClass::Blend:if(!copy(2,16))return failed();break;
    case D3D11StreamClass::Clear:if(!copy(2,16))return failed();break;
    case D3D11StreamClass::Uavs:{const auto n=std::size_t{count(2)};if(n>64 || !copy(3,n*pointer_bytes) || !copy(4,n*4))return failed();break;}
    case D3D11StreamClass::Targets:{
        const auto n=std::size_t{count(1)};if(n>8)return failed();
        std::array<std::uint64_t,8> targets{};
        if(values[2] && n){
            if(x86){std::array<std::uint32_t,8> narrow{};if(!d3d11_stream_read(stream,memory,values[2],narrow.data(),n*4,locked))return D3D11StreamQueued::Miss;std::copy_n(narrow.begin(),n,targets.begin());}
            else if(!d3d11_stream_read(stream,memory,values[2],targets.data(),n*8,locked))return D3D11StreamQueued::Miss;
        }
        if(!copy(2,n*pointer_bytes))return failed();
        stream.shadow_targets=targets;stream.shadow_depth=values[3];stream.shadow_valid=true;
        break;}
    case D3D11StreamClass::TargetsUavs:{
        // 數量 0xffffffff 是 KEEP 常數，不讀對應陣列（規格要求傳空指標，這裡也不複製）。
        const auto rtv=count(1),uav=count(5);
        if(rtv!=UINT32_MAX && (rtv>8 || !copy(2,std::size_t{rtv}*pointer_bytes)))return failed();
        if(uav!=UINT32_MAX && (uav>64 || !copy(6,std::size_t{uav}*pointer_bytes) || !copy(7,std::size_t{uav}*4)))return failed();
        break;}
    case D3D11StreamClass::Update:if(!copy(3,24) || !copy(4,update_bytes))return failed();break;
    case D3D11StreamClass::Copy:if(service.arguments>3 && !copy(8,24))return failed();break;
    default:return D3D11StreamQueued::Reject;
    }
    // UAV 可能讓輸出目標被解除綁定：這之後 OMGetRenderTargets 要看實際狀態。
    if(kind==D3D11StreamClass::Uavs || kind==D3D11StreamClass::TargetsUavs)stream.shadow_valid=false;
    // 排空時的合成框架：x64 在 slot+8 放返回位址位置、slot+48 起第 5 個以後的參數；PE32 在 slot+48 起放 stdcall 框架
    // （返回位址位置＋全部參數，最多 40 bytes，不與 arrays_offset 的陣列副本重疊）。
    std::uint64_t frame=slot+8;
    if(x86){
        frame=slot+stack_offset;std::memset(host+stack_offset,0,4);
        for(unsigned i=0;i<service.arguments;++i){const auto value=static_cast<std::uint32_t>(values[i]);std::memcpy(host+stack_offset+4+4*i,&value,4);}
    }else for(unsigned i=4;i<service.arguments;++i)std::memcpy(host+stack_offset+(i-4)*8,&values[i],8);
    auto& entry=stream.entries[index];
    entry.service=&service;entry.rip=state.rip.value;entry.rcx=values[0];entry.rdx=values[1];entry.r8=values[2];entry.r9=values[3];entry.rsp=frame;entry.arena_end=stream.arena_head;entry.snapshot_at=UINT64_MAX;entry.snapshot_end=stream.snapshot_head;
    // ClearDepthStencilView 的深度是第 4 個參數，x64 放在 XMM3。
    if(!x86 && kind==D3D11StreamClass::ClearDepth)for(unsigned i=0;i<4;++i)entry.xmm3[i]=state.xmm[3][i];
    entry.present=kind==D3D11StreamClass::Present;
    return_to_guest();
    // CopyStructureCount 寫入目的緩衝（第 2 個參數）：之後 Map 這個緩衝要排在它之後，和 Copy 的目的相同。
    const bool structure_count=kind==D3D11StreamClass::Scalar && service.arguments==4 && service.symbol=="CopyStructureCount";
    if(kind==D3D11StreamClass::Query || kind==D3D11StreamClass::Unmap || kind==D3D11StreamClass::Update || kind==D3D11StreamClass::Copy || structure_count){
        // 舊項目在處理完之後就沒有作用，偶爾清掉避免無限成長（位址重用時最多多等到已完成的序號，不影響正確性）。
        if(stream.pending.size()>4096){const auto done=stream.tail.load(std::memory_order_acquire);std::erase_if(stream.pending,[&](const auto& item){return item.second<=done;});}
        stream.pending[values[1]]=head+1;if(auto* const front=stream.front_maps.find(values[1]))front->pending=head+1;
        // Copy 的來源：之後 Map 寫入來源要排在這個 Copy 之後。CopyResource 的來源是第 3 個參數，CopySubresourceRegion 是第 7 個。
        if(kind==D3D11StreamClass::Copy){const auto source=values[service.arguments>3?6:2];stream.pending[source]=head+1;if(auto* const front=stream.front_maps.find(source))front->pending=head+1;}
    }
    if(d3d11_stream_relaxed_publish()){
        stream.head.store(head+1,std::memory_order_release);
        if(stream.sleeping.load(std::memory_order_relaxed)){stream.sleeping.store(0,std::memory_order_relaxed);stream.sleeping.notify_one();}
    }else{
        stream.head.store(head+1,std::memory_order_seq_cst);
        if(stream.sleeping.load(std::memory_order_seq_cst)){stream.sleeping.store(0,std::memory_order_seq_cst);stream.sleeping.notify_one();}
    }
    stream.enqueued.store(stream.enqueued.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
    return D3D11StreamQueued::Done;
}
inline void d3d11_stream_pause_cpu() noexcept {
#if defined(__aarch64__)
    __builtin_arm_yield();
#endif
}
// 等到序號處理完。不可持映射或圖形鎖。
// 呼叫者能否排入這條串流：固定擁有者，或共用生產者模式下的任何執行緒（實際排入仍要在入口取得生產端的鎖）。
bool d3d11_stream_producer(const D3D11CommandStream& stream,const std::uint64_t teb) noexcept {
    return stream.shared.load(std::memory_order_relaxed) || teb==stream.owner.load(std::memory_order_relaxed);
}
void d3d11_stream_wait(D3D11CommandStream& stream,const std::uint64_t target) noexcept {
    for(unsigned spins=0;stream.tail.load(std::memory_order_acquire)<target;++spins){
        if(spins<4096){d3d11_stream_pause_cpu();continue;}
        host_backoff(spins-4096);
    }
}
// 串流執行緒：完整分派與銷毀遞迴、深入 Metal 的呼叫，與 D3D12 提交執行緒相同給 16 MiB 堆疊。
bool d3d11_stream_spawn(D3D11CommandStream& stream,std::function<void()> body){
    auto start=std::make_unique<std::function<void()>>(std::move(body));
    pthread_attr_t attributes;pthread_attr_init(&attributes);pthread_attr_setstacksize(&attributes,std::size_t{16}<<20);
    const auto created=pthread_create(&stream.thread,&attributes,[](void* opaque)->void*{
        const std::unique_ptr<std::function<void()>> start(static_cast<std::function<void()>*>(opaque));(*start)();return nullptr;},start.get());
    pthread_attr_destroy(&attributes);
    if(created!=0)return false;
    (void)start.release();stream.started.store(true,std::memory_order_relaxed);
    return true;
}
// 全停時擋住串流執行緒：等它離開目前的命令（Dekker，配對迴圈裡的 busy）；佇列留著。回傳等待的奈秒數。
std::uint64_t d3d11_stream_pause(D3D11CommandStream& stream) noexcept {
    if(stream.paused.load(std::memory_order_relaxed))return 0;
    stream.paused.store(1,std::memory_order_seq_cst);
    stream.pauses.fetch_add(1,std::memory_order_relaxed);
    if(!stream.busy.load(std::memory_order_seq_cst))return 0;
    const auto started=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    for(unsigned spins=0;stream.busy.load(std::memory_order_seq_cst);++spins){
        if(spins<4096){d3d11_stream_pause_cpu();continue;}
        host_backoff(spins-4096);
    }
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-started;
}
void d3d11_stream_unpause(D3D11CommandStream& stream) noexcept {
    if(!stream.paused.load(std::memory_order_relaxed))return;
    stream.paused.store(0,std::memory_order_seq_cst);stream.paused.notify_one();
}
// 延遲內容的次要命令環（預設關閉，X64ARM_D3D11_DEFERRED_STREAM=1 開啟，見 d3d11_deferred_stream_enabled）：錄製執行緒在延遲內容上的設定、繪製與 Dispatch 原本每次都在 worker 同步錄製
// （取映射共用鎖與圖形鎖、查物件表、核對本地資格）；改為把參數複製進該內容自己的環後立刻回到客體，由專屬的宿主執行緒依序錄進 context->commands。
// 排入與重播沿用上方的 d3d11_stream_enqueue 與 d3d11_stream_loop。契約（其餘與檔頭相同）：
// - 只收 x64、沒有輸出的方法（見 d3d11_stream_entry 的次要環分支）。Map／Unmap 照舊在擁有者上同步執行、不等環清空：處理程式只動對應表、
//   資源與區塊池，不讀繫結。其餘方法先等自己的環清空再同步，FinishCommandList 因此看到完整的命令。
// - 順序：不在錄製執行緒上的 submit（擁有者的 Unmap、清空後的同步方法）把命令放進 Identity::side_commands 並標上當時的 head；錄製執行緒處理
//   序號 t 之前先併入標記不大於 t 的命令。side_commands 與 commands 都只在圖形鎖內存取。
// - 擁有者是目前在該內容上呼叫的執行緒；換執行緒時先等環清空（延遲內容本來就不能同時由兩條執行緒使用）。
// - 物件銷毀看內部參照，繫結的內部參照在錄製時才登記：擁有者自己的 Release 先等自己的環清空；協調者的同步點（完整服務、協調者本地路徑）先等
//   全部次要環清空，延後釋放清單也只在全部清空時處理。
// - 全停暫停、恢復與失敗重拋涵蓋全部次要環。環建立後不銷毀（客體映射與執行緒留著），內容銷毀時歸還給下一個延遲內容。
struct D3D11DeferredStreams {
    static constexpr std::size_t capacity=8;
    std::array<std::shared_ptr<D3D11CommandStream>,capacity> owned; // 只在協調者建立延遲內容時寫入。
    std::array<std::atomic<D3D11CommandStream*>,capacity> items{};
    std::array<std::atomic<std::uint64_t>,capacity> contexts{};      // 與 items 對齊：使用這條環的延遲內容，0 表示閒置。
    std::atomic<std::uint32_t> count{};
    D3D11CommandStream* find(const std::uint64_t context) const noexcept {
        if(!context)return nullptr;
        const auto n=count.load(std::memory_order_acquire);
        for(std::uint32_t i=0;i<n;++i)if(contexts[i].load(std::memory_order_relaxed)==context)return items[i].load(std::memory_order_acquire);
        return nullptr;
    }
    D3D11CommandStream* owned_by(const std::uint64_t teb) const noexcept {
        const auto n=count.load(std::memory_order_acquire);
        for(std::uint32_t i=0;i<n;++i)if(auto* const stream=items[i].load(std::memory_order_acquire);stream && contexts[i].load(std::memory_order_relaxed) &&
            stream->owner.load(std::memory_order_relaxed)==teb)return stream;
        return nullptr;
    }
    template<class Function> void for_each(Function function) const {
        const auto n=count.load(std::memory_order_acquire);
        for(std::uint32_t i=0;i<n;++i)if(auto* const stream=items[i].load(std::memory_order_acquire))function(*stream);
    }
};
D3D11DeferredStreams& d3d11_deferred_streams() noexcept {static D3D11DeferredStreams value;return value;}
// 預設關閉（X64ARM_D3D11_DEFERRED_STREAM=1 開啟）：延遲內容的錄製本來就只是附加到命令清單，多經一條環沒有省下工作；
// 繪製小測試與使用八個延遲內容的實際程式都略慢、CPU 用量較高。保留作對照。
bool d3d11_deferred_stream_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_DEFERRED_STREAM");return value && std::string_view(value)=="1";}();
    return enabled;
}
// 這條宿主執行緒正在重播的環（submit 據此分辨錄製執行緒與擁有者的同步路徑）。
thread_local const D3D11CommandStream* d3d11_stream_current=nullptr;
// 等一條次要環清空（不可持映射或圖形鎖）。全停中被擋住的先放行，清空後再擋回去。
void d3d11_deferred_stream_drain(D3D11CommandStream& stream) noexcept {
    const auto target=stream.head.load(std::memory_order_acquire);
    if(stream.tail.load(std::memory_order_acquire)==target)return;
    const bool paused=stream.paused.load(std::memory_order_relaxed)!=0;
    if(paused)d3d11_stream_unpause(stream);
    const auto started=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    stream.drain_waits.fetch_add(1,std::memory_order_relaxed);
    d3d11_stream_wait(stream,target);
    stream.drain_ns.fetch_add(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-started,std::memory_order_relaxed);
    if(paused)(void)d3d11_stream_pause(stream);
}
void d3d11_deferred_streams_drain() noexcept {
    if(!d3d11_deferred_streams().count.load(std::memory_order_relaxed))return;
    d3d11_deferred_streams().for_each([](D3D11CommandStream& stream){d3d11_deferred_stream_drain(stream);});
}
// 延遲內容的命令附加（圖形鎖內）。有次要命令環而且不在它的錄製執行緒上（擁有者的 Unmap、清空後的同步方法）時，環裡若還有命令沒錄完，
// 先放側邊佇列並標上當時的 head，由錄製執行緒依序併入；已清空且側邊佇列是空的就直接附加。
void d3d11_record_command(Identity& context,RecordedGraphicsCommand command){
    if(auto* const record=context.context_fields->record_stream;record && d3d11_stream_current!=record){
        const auto head=record->head.load(std::memory_order_acquire);
        if(!context.context_fields->side_commands.empty() || record->tail.load(std::memory_order_acquire)!=head){
            context.context_fields->side_commands.emplace_back(head,std::move(command));record->side_pending.store(1,std::memory_order_release);
            return;
        }
    }
    context.commands.push_back(std::move(command));
}
bool d3d11_deferred_streams_idle() noexcept {
    bool idle=true;
    d3d11_deferred_streams().for_each([&](const D3D11CommandStream& stream){if(stream.head.load(std::memory_order_acquire)!=stream.tail.load(std::memory_order_acquire))idle=false;});
    return idle;
}
}
// 下一個可走協調者本地路徑的 D3D11 呼叫改走全停的完整服務一次（windows_services.cpp 取用）：完整服務會清除串流擁有者，是切換生產者模式的安全點。
namespace detail {std::atomic<bool>& d3d11_stream_full_request() noexcept {static std::atomic<bool> request{};return request;}}
void WindowsServices::d3d11_stream_drain() noexcept {
    if(!d3d11_stream_)return;
    auto& stream=*d3d11_stream_;
    const auto target=stream.head.load(std::memory_order_acquire);
    if(stream.tail.load(std::memory_order_acquire)==target && !stream.foreign_ready.load(std::memory_order_acquire))return;
    const auto started=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    stream.drain_waits.fetch_add(1,std::memory_order_relaxed);
    d3d11_stream_wait(stream,target);
    for(unsigned spins=0;stream.foreign_ready.load(std::memory_order_acquire);++spins){
        if(spins<4096){d3d11_stream_pause_cpu();continue;}
        host_backoff(spins-4096);
    }
    stream.drain_ns.fetch_add(clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-started,std::memory_order_relaxed);
}
// 客體已恢復執行（worker 或協調服務進入）：解除全停時的暫停。
void WindowsServices::d3d11_stream_resume() noexcept {
    if(!d3d11_stream_)return;
    auto& stream=*d3d11_stream_;
    const bool records=d3d11_deferred_streams().count.load(std::memory_order_relaxed)!=0;
    bool paused=stream.paused.load(std::memory_order_relaxed)!=0;
    if(!paused && records)d3d11_deferred_streams().for_each([&](const D3D11CommandStream& record){if(record.paused.load(std::memory_order_relaxed))paused=true;});
    if(!paused)return;
    if(detail::parallel_mapping_mutex().held_exclusive())return;
    d3d11_stream_unpause(stream);
    if(records)d3d11_deferred_streams().for_each([](D3D11CommandStream& record){d3d11_stream_unpause(record);});
}
WindowsServices::D3D11StreamStep WindowsServices::d3d11_stream_entry(GuestState& state,GuestMemory& memory){
    auto& stream=*d3d11_stream_;
    d3d11_stream_resume();
    const auto* const descriptor=detail::runtime_stub_descriptor(stub_base_,state.rip);
    if(!descriptor)return D3D11StreamStep::Continue;
    const auto service_index=static_cast<std::size_t>(descriptor-runtime_service_descriptors().data());
    const auto kind=d3d11_stream_classes()[service_index];
    if(kind==D3D11StreamClass::Other || kind==D3D11StreamClass::NoDrain)return D3D11StreamStep::Continue;
    const auto stub_rip=state.rip.value;
    // 客體 vCPU 數在建立串流之後才設定（set_processor_count），在這裡跟上目前的值；只在改變時寫入。
    if(const auto processors=static_cast<unsigned>(runtime_.processor_count);d3d11_stream_guest_processors().load(std::memory_order_relaxed)!=processors)
        d3d11_stream_guest_processors().store(processors,std::memory_order_relaxed);
    // 純量方法改由核心入口直接排入：C++ 排入一次後請求登錄（d3d11_stream_resident_request）。
    const auto scalar_done=[&]{if(std::atomic_ref(d3d11_resident_descriptor().enabled).load(std::memory_order_relaxed) &&
        d3d11_stream_resident_scalar(service_index))d3d11_stream_resident_request(service_index,stub_rip);};
    // 前端 Map／Unmap 成功後同樣請求登錄核心入口（類別 6／7）。
    const auto front_done=scalar_done;
    // 串流執行緒失敗：交回協調者，由完整服務邊界重新拋出。
    if(stream.failed.load(std::memory_order_relaxed))return D3D11StreamStep::Refuse;
    if(x86_){
        // PE32（stdcall）：this 與參數在堆疊 [esp+4] 起，執行緒以 FS（32 位元 TEB）辨識。只排入不必看物件狀態的設定、清除與繪製類；
        // Map／Unmap 與 x64 相同只等同一資源上排隊的命令，之後在 worker 同步執行；Present 排空後交回協調者；其餘先排空再同步。
        const auto sp=state.reg(Gpr::Rsp);std::array<std::uint32_t,3> frame{};
        // 頁快取（stream.pages、page_generation）是擁有者私有的，沒有同步：其他執行緒不可讀寫，持映射共用鎖直接讀自己的堆疊。
        // 原本任何執行緒都先經快取讀框架：兩條執行緒同時呼叫時快取項被寫到一半，擁有者會讀到另一條執行緒的堆疊頁，
        // 把錯的 this／資源／返回位址排入或返回（多執行緒同時使用裝置的 PE32 程式間歇當掉）。
        const bool owner_thread=state.fs_base==stream.owner.load(std::memory_order_relaxed);
        bool read=false;
        if(owner_thread){
            stream.page_generation=memory.native_borrow_generation();
            read=d3d11_stream_read(stream,memory,sp,frame.data(),sizeof(frame),false);
            if(!read){
                const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
                try{read=d3d11_stream_read(stream,memory,sp,frame.data(),sizeof(frame),true);}catch(const MemoryFault&){read=false;}
            }
        }else{
            const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
            try{memory.read(GuestAddress{sp},std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(frame.data()),sizeof(frame)));read=true;}
            catch(const MemoryFault&){read=false;}
        }
        const std::uint64_t self=read?frame[1]:0,resource=read?frame[2]:0;
        const bool owner32=owner_thread && self && self==stream.context.load(std::memory_order_relaxed);
        const auto sync32=[&]{
            if(owner32 || (self && self==stream.context.load(std::memory_order_relaxed)))stream.shadow_valid=false;
            stream.constant_epoch.fetch_add(1,std::memory_order_release);
            if(stream.head.load(std::memory_order_relaxed)!=stream.tail.load(std::memory_order_acquire))stream.drains_by_service[service_index].fetch_add(1,std::memory_order_relaxed);
            d3d11_stream_drain();return D3D11StreamStep::Continue;
        };
        if(!read)return sync32();
        const auto wait_resource=[&]{
            if(const auto found=stream.pending.find(resource);found!=stream.pending.end() && stream.tail.load(std::memory_order_acquire)<found->second)d3d11_stream_wait(stream,found->second);
        };
        // 讀 n 個堆疊參數（[esp]＝返回位址、[esp+4] 起依序是 this 與參數）；頁快取沒命中就持映射共用鎖重讀。
        const auto read_frame=[&](std::uint32_t* out,std::size_t count){
            if(d3d11_stream_read(stream,memory,sp,out,4*count,false))return true;
            const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
            try{return d3d11_stream_read(stream,memory,sp,out,4*count,true);}catch(const MemoryFault&){return false;}
        };
        switch(kind){
        case D3D11StreamClass::Map:{
            if(!owner32){if(d3d11_deferred_no_drain(self))return D3D11StreamStep::Continue;return sync32();}
            // Map(this, pResource, Subresource, MapType, MapFlags, pMappedResource)。
            std::array<std::uint32_t,7> map{};if(!read_frame(map.data(),map.size()))return sync32();
            const bool do_not_wait=(map[5]&0x100000U)!=0;
            if(!do_not_wait)wait_resource();
            // 前端路徑：擁有者私有表中的持久 WRITE_DISCARD 緩衝直接回傳同一塊客體區塊（D3D11_MAPPED_SUBRESOURCE 在 PE32 為 12 bytes），
            // 不等串流執行緒；之後的 Unmap 把內容複製進快照區再排入上傳。
            if(!map[3] && map[4]==4 && !(map[5]&~0x100000U) && map[6]){
                if(const auto epoch=stream.front_epoch.load(std::memory_order_acquire);epoch!=stream.front_epoch_seen){
                    const std::lock_guard lock(stream.front_dropped_mutex);
                    for(const auto pointer:stream.front_dropped)if(auto* const dropped=stream.front_maps.find(pointer);dropped && !dropped->mapped)stream.front_maps.erase(dropped);
                    stream.front_dropped.clear();stream.front_epoch_seen=epoch;
                }
                if(auto* const found=stream.front_maps.find(resource);found && !found->mapped && found->pointer<=UINT32_MAX){
                    bool done=false;
                    {
                        const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
                        try{
                            const std::uint64_t out=map[6];
                            if(!memory.is_copy_on_write(GuestAddress{out}) && !memory.is_copy_on_write(GuestAddress{out+11})){
                                const std::array<std::uint32_t,3> result{static_cast<std::uint32_t>(found->pointer),found->row,found->depth};
                                memory.write(GuestAddress{out},{reinterpret_cast<const std::uint8_t*>(result.data()),sizeof(result)});
                                done=true;
                            }
                        }catch(const MemoryFault&){done=false;}catch(const HostCallFault&){done=false;}
                    }
                    if(done){
                        found->mapped=1;
                        stream.front_maps_taken.store(stream.front_maps_taken.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
                        state.rip=GuestAddress{map[0]};state.reg(Gpr::Rax)=0;state.reg(Gpr::Rsp)=sp+4+4*6;state.rep_compare={};
                        return D3D11StreamStep::Done;
                    }
                }
            }
            return D3D11StreamStep::Continue;
        }
        case D3D11StreamClass::GetData:{
            // pending 同樣是擁有者私有的表：其他執行緒與 x64 相同走同步路徑。
            if(!owner32){if(d3d11_deferred_no_drain(self))return D3D11StreamStep::Continue;return sync32();}
            // End 還沒處理到：回 S_FALSE；已處理就在 worker 同步讀結果（不必排空整條佇列）。
            if(const auto found=stream.pending.find(resource);found!=stream.pending.end() && stream.tail.load(std::memory_order_acquire)<found->second){
                bool done=false;
                {
                    const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
                    try{const WindowsCall arg(state,memory,*descriptor);arg.return_to(state,1);done=true;}
                    catch(const MemoryFault&){}catch(const HostCallFault&){}
                }
                if(done){state.rep_compare={};return D3D11StreamStep::Done;}
                return sync32();
            }
            return D3D11StreamStep::Continue;
        }
        case D3D11StreamClass::Unmap:case D3D11StreamClass::Query:break;
        case D3D11StreamClass::Present:
            d3d11_stream_drain();return D3D11StreamStep::Coordinator;
        case D3D11StreamClass::Scalar:case D3D11StreamClass::Shader:case D3D11StreamClass::Constants:case D3D11StreamClass::Pointers:
        case D3D11StreamClass::VertexBuffers:case D3D11StreamClass::Viewports:case D3D11StreamClass::Scissors:case D3D11StreamClass::Blend:
        case D3D11StreamClass::Clear:case D3D11StreamClass::ClearDepth:case D3D11StreamClass::Targets:case D3D11StreamClass::Uavs:
        case D3D11StreamClass::TargetsUavs:break;
        default:return sync32();
        }
        if(!owner32){if(d3d11_deferred_no_drain(self))return D3D11StreamStep::Continue;return sync32();}
        if(kind==D3D11StreamClass::Scalar && d3d11_stream_flush_waits(*descriptor))return sync32();
        // 環滿：與 x64 相同不持鎖等出八分之一的空位。
        const auto head=stream.head.load(std::memory_order_relaxed);
        if(head-stream.cached_tail>=stream.slots){
            stream.cached_tail=stream.tail.load(std::memory_order_acquire);
            if(head-stream.cached_tail>=stream.slots){
                stream.full_waits.store(stream.full_waits.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
                d3d11_stream_wait(stream,head-stream.slots+stream.slots/8);stream.cached_tail=stream.tail.load(std::memory_order_acquire);
            }
        }
        if(kind==D3D11StreamClass::Unmap){
            // 前端路徑的 Unmap（Subresource 0、這個緩衝目前由前端路徑對應中）：內容複製進快照區後排入上傳，不讀物件狀態。
            std::array<std::uint32_t,4> unmap{};
            if(read_frame(unmap.data(),unmap.size()) && !unmap[3])if(auto* const found=stream.front_maps.find(resource);found && found->mapped){
                std::optional<std::uint64_t> at;
                for(unsigned spins=0;!(at=d3d11_stream_snapshot_alloc(stream,found->size));++spins){
                    if(stream.failed.load(std::memory_order_relaxed))return D3D11StreamStep::Refuse;
                    if(spins<4096){d3d11_stream_pause_cpu();continue;}
                    host_backoff(spins-4096);
                }
                auto* const copy_to=stream.snapshot.get()+*at;
                if(!d3d11_stream_read(stream,memory,found->pointer,copy_to,found->size,false)){
                    const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
                    (void)d3d11_stream_read(stream,memory,found->pointer,copy_to,found->size,true);
                }
                auto& entry=stream.entries[head&(stream.slots-1)];
                entry.service=descriptor;entry.rip=state.rip.value;entry.rcx=self;entry.rdx=resource;entry.r8=0;entry.r9=0;entry.rsp=0;entry.arena_end=stream.arena_head;
                entry.snapshot_at=*at;entry.snapshot_size=found->size;entry.snapshot_end=stream.snapshot_head;entry.present=false;
                found->mapped=0;
                state.rip=GuestAddress{unmap[0]};state.reg(Gpr::Rax)=0;state.reg(Gpr::Rsp)=sp+4+4*3;state.rep_compare={};
                stream.head.store(head+1,std::memory_order_seq_cst);
                if(stream.sleeping.load(std::memory_order_seq_cst)){stream.sleeping.store(0,std::memory_order_seq_cst);stream.sleeping.notify_one();}
                stream.enqueued.store(stream.enqueued.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
                stream.front_unmaps_taken.store(stream.front_unmaps_taken.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
                return D3D11StreamStep::Done;
            }
            // 與 x64 相同排入：上傳在串流執行緒依序進行，之前排隊的繪製仍讀到舊內容；之後同一資源的 Map 會等這筆完成。
            // 要看物件狀態（持久映射、子資源），持映射共用鎖與圖形鎖核對；不合資格就先排空整條佇列再同步執行。
            bool done=false;
            {
                const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
                try{
                    std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
                    std::uint32_t width=0;
                    if(d3d11_stream_object_eligible(state,memory,*descriptor,false,width))
                        done=d3d11_stream_enqueue(stream,state,memory,*descriptor,kind,0,true,true)==D3D11StreamQueued::Done;
                }catch(const MemoryFault&){done=false;}catch(const HostCallFault&){done=false;}
            }
            if(done){state.rep_compare={};return D3D11StreamStep::Done;}
            stream.rejected.store(stream.rejected.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
            return sync32();
        }
        auto queued=d3d11_stream_enqueue(stream,state,memory,*descriptor,kind,0,false,true);
        if(queued==D3D11StreamQueued::Miss){
            const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
            try{
                stream.locked_enqueues.store(stream.locked_enqueues.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
                queued=d3d11_stream_enqueue(stream,state,memory,*descriptor,kind,0,true,true);
            }catch(const MemoryFault&){queued=D3D11StreamQueued::Reject;}catch(const HostCallFault&){queued=D3D11StreamQueued::Reject;}
        }
        if(queued==D3D11StreamQueued::Done){state.rep_compare={};return D3D11StreamStep::Done;}
        stream.rejected.store(stream.rejected.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
        return sync32();
    }
    // 延遲內容的次要命令環（見 D3D11DeferredStreams）。
    if(d3d11_deferred_streams().count.load(std::memory_order_relaxed)){
        if(auto* const record_stream=d3d11_deferred_streams().find(state.reg(Gpr::Rcx))){
            auto& record=*record_stream;
            if(record.failed.load(std::memory_order_relaxed))return D3D11StreamStep::Refuse;
            const auto drain_record=[&]{
                const auto target=record.head.load(std::memory_order_relaxed);
                if(record.tail.load(std::memory_order_acquire)==target)return;
                record.drains_by_service[service_index].fetch_add(1,std::memory_order_relaxed);
                d3d11_deferred_stream_drain(record);
            };
            // 換執行緒：前一位排入的命令錄完才換手；擁有者私有的快取重新開始。
            if(record.owner.load(std::memory_order_relaxed)!=state.gs_base){
                drain_record();
                record.owner.store(state.gs_base,std::memory_order_relaxed);
                record.cached_tail=record.tail.load(std::memory_order_acquire);record.shadow_valid=false;
                record.constant_epoch.fetch_add(1,std::memory_order_release);
            }
            switch(kind){
            case D3D11StreamClass::Map:case D3D11StreamClass::Unmap:return D3D11StreamStep::Continue;
            case D3D11StreamClass::Scalar:case D3D11StreamClass::Query:case D3D11StreamClass::Copy:case D3D11StreamClass::Shader:case D3D11StreamClass::Constants:
            case D3D11StreamClass::Pointers:case D3D11StreamClass::VertexBuffers:case D3D11StreamClass::Viewports:case D3D11StreamClass::Scissors:
            case D3D11StreamClass::Blend:case D3D11StreamClass::Uavs:case D3D11StreamClass::Targets:case D3D11StreamClass::TargetsUavs:
            case D3D11StreamClass::Clear:case D3D11StreamClass::ClearDepth:break;
            default:
                // 有輸出或要看物件狀態的方法：等自己的環清空後照舊同步執行；同步方法可能更動繫結，常數緩衝的去重快取失效。
                record.shadow_valid=false;record.constant_epoch.fetch_add(1,std::memory_order_release);
                drain_record();return D3D11StreamStep::Continue;
            }
            // 環滿：與主環相同，不持鎖等出八分之一的空位。
            if(const auto head=record.head.load(std::memory_order_relaxed);head-record.cached_tail>=record.slots){
                record.cached_tail=record.tail.load(std::memory_order_acquire);
                if(head-record.cached_tail>=record.slots){
                    const auto started=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
                    record.full_waits.store(record.full_waits.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
                    d3d11_stream_wait(record,head-record.slots+record.slots/8);
                    record.full_ns.store(record.full_ns.load(std::memory_order_relaxed)+clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-started,std::memory_order_relaxed);
                    record.cached_tail=record.tail.load(std::memory_order_acquire);
                }
            }
            record.page_generation=memory.native_borrow_generation();
            auto queued=d3d11_stream_enqueue(record,state,memory,*descriptor,kind,0,false);
            if(queued==D3D11StreamQueued::Miss){
                // 頁快取沒命中：持共用映射鎖重來（順便填快取）；故障時放棄這一槽，走同步路徑。
                const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
                try{
                    record.locked_enqueues.store(record.locked_enqueues.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
                    queued=d3d11_stream_enqueue(record,state,memory,*descriptor,kind,0,true);
                }catch(const MemoryFault&){queued=D3D11StreamQueued::Reject;}catch(const HostCallFault&){queued=D3D11StreamQueued::Reject;}
            }
            if(queued==D3D11StreamQueued::Done){state.rep_compare={};return D3D11StreamStep::Done;}
            record.rejected.store(record.rejected.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
            record.shadow_valid=false;record.constant_epoch.fetch_add(1,std::memory_order_release);
            drain_record();return D3D11StreamStep::Continue;
        }
        // 擁有者自己的 Release：排入的繫結錄完（內部參照登記）之後才判斷是不是最後一次。
        if(kind==D3D11StreamClass::Release)if(auto* const own=d3d11_deferred_streams().owned_by(state.gs_base))d3d11_deferred_stream_drain(*own);
    }
    // 共用生產者模式（X64ARM_D3D11_STREAM_SHARED=0 關閉；X64ARM_D3D11_STREAM_SHARED_CALLS=<非擁有者的呼叫次數>，預設 4096）：
    // 立即內容的命令環原本只有一個生產者（先認領的執行緒），其他執行緒在同一個內容上的每次呼叫都走同步路徑（先等佇列清空）。
    // 遊戲若讓多條執行緒共用立即內容（自己加鎖，或靠 ID3D10Multithread 的逐呼叫保護而真的同時呼叫），同步路徑會成為主要成本
    // （有程式由第二條執行緒送出大部分立即內容呼叫）。進入這個模式後 owner 欄位兼作生產端的鎖：每次呼叫在這個入口取得（owner＝自己的 TEB）、
    // 離開時放掉（owner＝0），持有期間照擁有者路徑排入，等於 D3D11 逐呼叫的臨界區段，環仍然一次只有一個生產者。
    // 契約：
    //  - 核心的常駐直寫入口以 owner 等於自己的 TEB 為條件，鎖只在 C++ 入口內持有，所以常駐入口在這個模式一律落回這裡。
    //  - 處理程式（入口返回後才執行）看到的 owner 不是自己：擁有者專屬的最佳化（前端 Map、只等同一資源）都不啟用，走非擁有者的保守路徑。
    //    因此 Map 在這裡一律先等同一資源排隊的命令（含 DO_NOT_WAIT），處理程式不必再看佇列。
    //  - 等待（清空、等同一資源、等上一個呈現）之前先放掉鎖，不讓其他生產者跟著等；環滿與快照區滿的短等待持鎖。
    //  - 進入模式的安全點：擁有者自己在這個入口（此時不在常駐入口內）把前端對應轉回物件、清掉 owner；或完整服務清除擁有者後的重新認領
    //    （提出請求的那次呼叫會要求走全停的完整服務，見 detail::d3d11_stream_full_request）。
    //  - x86 不啟用（另一條入口）。
    struct ProducerHold {
        D3D11CommandStream* stream{};
        void release() noexcept {if(stream){stream->owner.store(0,std::memory_order_release);stream=nullptr;}}
        ~ProducerHold(){release();}
    } producer;
    //  - 離開模式：背景執行緒只在載入期間用過立即內容時，之後長時間只剩一條執行緒在排入，逐次取放鎖也用不到常駐入口。持鎖的執行緒數到
    //    自己連續排入達門檻、且沒有前端對應中的資源，就把鎖留著當固定擁有者。等鎖的執行緒看到模式已改變就改走非擁有者的流程。
    bool shared_call=false;
    const auto acquire=[&]{
        std::uint64_t expected=0;
        for(unsigned spins=0;!stream.owner.compare_exchange_weak(expected,state.gs_base,std::memory_order_acquire,std::memory_order_relaxed);++spins){
            expected=0;
            if(stream.failed.load(std::memory_order_relaxed) || !stream.shared.load(std::memory_order_acquire))return false;
            if(spins<2048){d3d11_stream_pause_cpu();continue;}
            if(spins==2048)stream.shared_contended.fetch_add(1,std::memory_order_relaxed);
            host_backoff(spins-2048);
        }
        producer.stream=&stream;return true;
    };
    if(stream.share_request.load(std::memory_order_relaxed) && !stream.shared.load(std::memory_order_relaxed) &&
       stream.context.load(std::memory_order_relaxed) && state.gs_base==stream.owner.load(std::memory_order_relaxed)){
        {
            // 鎖序：映射共用 → 圖形。前端路徑對應中的資源轉回物件上（之後的 Unmap 走一般路徑），表清空後這個模式不再使用。
            const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
            std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
            if(d3d11_)stream.front_maps.for_each([&](D3D11FrontMapTable::Entry& map){
                if(!map.mapped)return;
                const auto found=d3d11_->objects.find_fast(map.key);
                if(found!=d3d11_->objects.end() && found->second.identity)found->second.identity->subresource_maps.emplace(0U,Identity::SubresourceMap{map.pointer,map.size,4U});
                map.mapped=0;
            });
            stream.front_maps.clear();stream.front_owner=0;stream.front_context=0;
        }
        stream.shared.store(true,std::memory_order_release);stream.owner.store(0,std::memory_order_release);
    }
    if(stream.shared.load(std::memory_order_relaxed)){
        const auto context=stream.context.load(std::memory_order_relaxed);
        if(context && (state.reg(Gpr::Rcx)==context || kind==D3D11StreamClass::Release || kind==D3D11StreamClass::Present)){
            if(!acquire()){if(stream.failed.load(std::memory_order_relaxed))return D3D11StreamStep::Refuse;}
            else if(stream.context.load(std::memory_order_relaxed)!=context)producer.release();
            else{
                shared_call=true;++stream.shared_entries;
                static const bool trace_switch=std::getenv("X64ARM_TRACE_D3D11_SHARED")!=nullptr;
                if(trace_switch && stream.shared_last!=state.gs_base && kind!=D3D11StreamClass::Present && stream.shared_switches>2000 && stream.shared_switches<2400)
                    std::fprintf(stderr,"[d3d11_shared_switch] teb=%llx after=%llu method=%.*s\n",static_cast<unsigned long long>(state.gs_base),static_cast<unsigned long long>(stream.shared_solo),static_cast<int>(descriptor->symbol.size()),descriptor->symbol.data());
                static const std::uint64_t solo_calls=[]()->std::uint64_t{const auto* value=std::getenv("X64ARM_D3D11_STREAM_SHARED_SOLO");return value && *value?std::strtoull(value,nullptr,10):262144;}();
                if(!stream.shared_solo_limit)stream.shared_solo_limit=solo_calls;
                // 呈現不算換人：固定擁有者模式下別的執行緒呈現走信箱，不必共用。
                if(stream.shared_last!=state.gs_base && kind==D3D11StreamClass::Present){
                }else if(stream.shared_last!=state.gs_base){
                    stream.shared_last=state.gs_base;stream.shared_solo_most=std::max(stream.shared_solo_most,stream.shared_solo);stream.shared_solo=0;++stream.shared_switches;
                }else if(solo_calls && ++stream.shared_solo>=stream.shared_solo_limit){
                    bool mapped=false;stream.front_maps.for_each([&](const D3D11FrontMapTable::Entry& map){mapped|=map.mapped!=0;});
                    stream.shared_solo=0;
                    if(!mapped){
                        stream.shared_solo_limit=std::min(stream.shared_solo_limit*2,solo_calls*64);stream.shared_leaves.fetch_add(1,std::memory_order_relaxed);
                        stream.front_owner=state.gs_base;stream.front_context=context;
                        stream.foreign_calls.store(0,std::memory_order_relaxed);stream.share_request.store(false,std::memory_order_relaxed);
                        stream.shared.store(false,std::memory_order_release);producer.stream=nullptr;shared_call=false;
                    }
                }
            }
        }
    }
    const bool owner=state.reg(Gpr::Rcx) && state.reg(Gpr::Rcx)==stream.context.load(std::memory_order_relaxed) && state.gs_base==stream.owner.load(std::memory_order_relaxed);
    const auto sync=[&]{
        // 同步方法之後的輸出目標可能變了（例如 ClearState），影子失效到下一次排入 OMSetRenderTargets。
        if(owner || state.reg(Gpr::Rcx)==stream.context.load(std::memory_order_relaxed)){
            stream.shadow_valid=false;
        }
        // 新版介面的 this 可能是同一個 context 的另一個指標；同步路徑一律讓綁定快取失效。
        stream.constant_epoch.fetch_add(1,std::memory_order_release);
        if(stream.head.load(std::memory_order_relaxed)!=stream.tail.load(std::memory_order_acquire))stream.drains_by_service[service_index].fetch_add(1,std::memory_order_relaxed);
        producer.release();
        d3d11_stream_drain();return D3D11StreamStep::Continue;
    };
    if(kind==D3D11StreamClass::Release){
        // 非最後一次釋放只改計數。最後一次：佇列裡可能還有對它的參照，要排在那些命令之後；客體已經沒有參照，回傳值固定是 0。
        // 擁有者以外的執行緒不能排入，先清空。
        bool done=false;
        {
            const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
            std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
            try{
                const auto release=d3d11_stream_release(state,memory,*descriptor);
                if(release==1)done=true;
                else if(release==2 && stream.context.load(std::memory_order_relaxed) && state.gs_base==stream.owner.load(std::memory_order_relaxed) &&
                        stream.head.load(std::memory_order_relaxed)-stream.tail.load(std::memory_order_acquire)<stream.slots){
                    stream.page_generation=memory.native_borrow_generation();
                    done=d3d11_stream_enqueue(stream,state,memory,*descriptor,kind,0,true)==D3D11StreamQueued::Done;
                }
            }catch(const MemoryFault&){}catch(const HostCallFault&){}
        }
        if(done){state.rep_compare={};return D3D11StreamStep::Done;}
        return sync();
    }
    if(kind==D3D11StreamClass::Present){
        // Present 也排入：客體不必等這一幀做完才開始下一幀（DXGI 本來就允許排隊，預設最多 3 幀），佇列裡最多一個 Present。
        // 不合資格（別的執行緒、TEST／DO_NOT_WAIT、測試用關閉幀數）照舊走全停的完整服務，但先在這裡等佇列清空，其他執行緒不必跟著等。
        static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_STREAM_PRESENT");return !value || std::string_view(value)!="0";}();
        // 有些引擎用獨立執行緒呈現，它不是環的生產者：走信箱，不必排空也不必全停。X64ARM_D3D11_STREAM_FOREIGN_PRESENT=0 關閉。
        static const bool foreign_enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_STREAM_FOREIGN_PRESENT");return !value || std::string_view(value)!="0";}();
        if(enabled && foreign_enabled && state.gs_base!=stream.owner.load(std::memory_order_relaxed) &&
           !(static_cast<std::uint32_t>(state.reg(Gpr::R8))&~0x200U) && !graphics_close_frame_limit()){
            // DXGI 的排隊上限由這裡與命令執行緒的「最多一個呈現」共同擋住。全停要等全部 worker 停下才會暫停串流執行緒，這裡不會互等。
            for(unsigned spins=0;stream.foreign_ready.load(std::memory_order_acquire);++spins){
                if(stream.failed.load(std::memory_order_relaxed))return D3D11StreamStep::Refuse;
                if(spins<4096){d3d11_stream_pause_cpu();continue;}
                host_backoff(spins-4096);
            }
            bool done=false;
            {
                const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
                std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
                try{
                    if(d3d11_stream_present_eligible(state)){
                        const auto sp=state.reg(Gpr::Rsp);
                        const auto return_target=memory.load(GuestAddress{sp},64);
                        auto& entry=stream.foreign;
                        entry=D3D11CommandStream::Entry{};
                        entry.service=descriptor;entry.rip=state.rip.value;entry.rcx=state.reg(Gpr::Rcx);entry.rdx=state.reg(Gpr::Rdx);entry.r8=state.reg(Gpr::R8);entry.r9=state.reg(Gpr::R9);
                        // Present 只有三個暫存器參數，處理程式只從 sp 讀返回位址：指向不會被環寫入的槽就好。
                        entry.rsp=stream.guest_base+(D3D11CommandStream::slot_capacity-1)*D3D11CommandStream::slot_bytes+8;
                        entry.present=true;
                        stream.foreign_after=stream.head.load(std::memory_order_acquire);
                        state.rip=GuestAddress{return_target};state.reg(Gpr::Rax)=0;state.reg(Gpr::Rsp)=sp+8;
                        done=true;
                    }
                }catch(const MemoryFault&){}catch(const HostCallFault&){}
            }
            if(done){
                present_thread_=resident_context_key(state);
                stream.foreign_presents.fetch_add(1,std::memory_order_release);
                stream.foreign_ready.store(1,std::memory_order_seq_cst);
                if(stream.sleeping.load(std::memory_order_seq_cst)){stream.sleeping.store(0,std::memory_order_seq_cst);stream.sleeping.notify_one();}
                state.rep_compare={};return D3D11StreamStep::Done;
            }
        }
        if(enabled && stream.context.load(std::memory_order_relaxed) && state.gs_base==stream.owner.load(std::memory_order_relaxed) &&
           !(static_cast<std::uint32_t>(state.reg(Gpr::R8))&~0x200U) && !graphics_close_frame_limit()){
            if(shared_call){
                const auto target=stream.present_sequence;producer.release();d3d11_stream_wait(stream,target);
                if(!acquire()){if(stream.failed.load(std::memory_order_relaxed))return D3D11StreamStep::Refuse;d3d11_stream_drain();return D3D11StreamStep::Coordinator;}
            }
            else d3d11_stream_wait(stream,stream.present_sequence);
            const auto head=stream.head.load(std::memory_order_relaxed);
            if(head-stream.cached_tail>=stream.slots){stream.cached_tail=stream.tail.load(std::memory_order_acquire);if(head-stream.cached_tail>=stream.slots)d3d11_stream_wait(stream,head-stream.slots+64);}
            stream.page_generation=memory.native_borrow_generation();
            bool done=false;
            {
                const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
                std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
                try{if(d3d11_stream_present_eligible(state))done=d3d11_stream_enqueue(stream,state,memory,*descriptor,kind,0,true)==D3D11StreamQueued::Done;}
                catch(const MemoryFault&){}catch(const HostCallFault&){}
            }
            if(done){
                // 處理程式在串流執行緒上不更新：著色器背景編譯要認得呈現執行緒。
                present_thread_=resident_context_key(state);
                stream.present_sequence=head+1;stream.shadow_valid=false;state.rep_compare={};return D3D11StreamStep::Done;
            }
        }
        producer.release();
        d3d11_stream_drain();
        return D3D11StreamStep::Coordinator;
    }
    // 非擁有者在立即內容上的呼叫頻率：一秒內達門檻就提出共用生產者模式的請求（見上方 ProducerHold 的說明）。
    if(!owner && !shared_call && state.reg(Gpr::Rcx) && state.reg(Gpr::Rcx)==stream.context.load(std::memory_order_relaxed) &&
       !stream.share_request.load(std::memory_order_relaxed)){
        static const unsigned share_calls=[] {
            const auto* enabled=std::getenv("X64ARM_D3D11_STREAM_SHARED");if(enabled && std::string_view(enabled)=="0")return 0U;
            const auto* value=std::getenv("X64ARM_D3D11_STREAM_SHARED_CALLS");const auto parsed=value?std::strtoul(value,nullptr,10):0UL;
            return parsed>=2 && parsed<=1000000?static_cast<unsigned>(parsed):4096U;
        }();
        if(share_calls){
            // 以占比判斷，不看時間：非擁有者被清空拖慢時每秒次數不高，仍是該共用的情況。同一段期間擁有者排入不超過 32 倍才算。
            const auto calls=stream.foreign_calls.fetch_add(1,std::memory_order_relaxed)+1;
            const auto head_now=stream.head.load(std::memory_order_relaxed);
            if(calls==1)stream.foreign_head.store(head_now,std::memory_order_relaxed);
            else if(calls>=share_calls){
                stream.foreign_calls.store(0,std::memory_order_relaxed);
                if(head_now-stream.foreign_head.load(std::memory_order_relaxed)<=std::uint64_t{share_calls}*32){
                    stream.share_request.store(true,std::memory_order_release);
                    // 擁有者可能很久不回到這個入口（全走常駐入口，或正在等待）：這次呼叫改走全停的完整服務（不走協調者本地路徑），
                    // 由它清除擁有者，下一次認領時進入共用模式。
                    detail::d3d11_stream_full_request().store(true,std::memory_order_release);
                    d3d11_stream_drain();return D3D11StreamStep::Coordinator;
                }
            }
        }
    }
    // 延遲內容的呼叫不屬於這條串流，也不依賴它的進度：直接走一般處理，不清空。
    if(!owner && kind!=D3D11StreamClass::Sync && d3d11_deferred_no_drain(state.reg(Gpr::Rcx)))return D3D11StreamStep::Continue;
    if(!owner || kind==D3D11StreamClass::Sync || (kind==D3D11StreamClass::Scalar && d3d11_stream_flush_waits(*descriptor)))return sync();
    if(kind==D3D11StreamClass::Map){
        // 同一資源的 Unmap 還沒處理時，客體不能拿到（同一塊）區塊來寫。Map 本身照常同步，不依賴其他命令。DO_NOT_WAIT 不等（見 d3d11_map_do_not_wait）。
        if(const auto found=stream.pending.find(state.reg(Gpr::Rdx));found!=stream.pending.end() && stream.tail.load(std::memory_order_acquire)<found->second &&
           (shared_call || !d3d11_map_do_not_wait(state,memory,true))){
            const auto target=found->second;producer.release();d3d11_stream_wait(stream,target);
            if(shared_call && !acquire())return stream.failed.load(std::memory_order_relaxed)?D3D11StreamStep::Refuse:sync();
        }
        if(!static_cast<std::uint32_t>(state.reg(Gpr::R8)) && static_cast<std::uint32_t>(state.reg(Gpr::R9))==4){
            if(const auto epoch=stream.front_epoch.load(std::memory_order_acquire);epoch!=stream.front_epoch_seen){
                const std::lock_guard lock(stream.front_dropped_mutex);
                // 共用生產者模式的候選（處理程式放入）：先加入再處理撤銷，同一輪又加入又撤銷的以撤銷為準。
                for(const auto& added:stream.front_added)if(auto* const front=stream.front_maps.insert(added.key);front && !front->mapped){
                    const auto queued=stream.pending.find(added.key);
                    front->pointer=added.pointer;front->size=added.size;front->row=added.row;front->depth=added.depth;
                    front->pending=queued!=stream.pending.end()?queued->second:0;
                }
                stream.front_added.clear();
                for(const auto pointer:stream.front_dropped)if(auto* const dropped=stream.front_maps.find(pointer);dropped && !dropped->mapped)stream.front_maps.erase(dropped);
                stream.front_dropped.clear();stream.front_epoch_seen=epoch;
            }
            if(auto* const found=stream.front_maps.find(state.reg(Gpr::Rdx));found && !found->mapped){
                // [sp] 返回位址、[sp+40] MapFlags、[sp+48] D3D11_MAPPED_SUBRESOURCE*。旗標只接受 0 與 DO_NOT_WAIT（這裡不會等 GPU）。
                const auto sp=state.reg(Gpr::Rsp);std::uint64_t return_target=0;std::array<std::uint64_t,2> stack{};bool done=false;
                {
                    const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
                    try{
                        stream.page_generation=memory.native_borrow_generation();
                        if(d3d11_stream_read(stream,memory,sp,&return_target,8,true) && d3d11_stream_read(stream,memory,sp+40,stack.data(),16,true) &&
                           !(static_cast<std::uint32_t>(stack[0])&~0x100000U) && stack[1] && stack[1]<=UINT64_MAX-15 &&
                           !memory.is_copy_on_write(GuestAddress{stack[1]}) && !memory.is_copy_on_write(GuestAddress{stack[1]+15})){
                            const std::array<std::uint64_t,2> result{found->pointer,found->row|(std::uint64_t{found->depth}<<32)};
                            memory.write(GuestAddress{stack[1]},{reinterpret_cast<const std::uint8_t*>(result.data()),sizeof(result)});
                            done=true;
                        }
                    }catch(const MemoryFault&){done=false;}catch(const HostCallFault&){done=false;}
                }
                if(done){
                    found->mapped=1;
                    stream.front_maps_taken.store(stream.front_maps_taken.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
                    front_done();
                    state.rip=GuestAddress{return_target};state.reg(Gpr::Rax)=0;state.reg(Gpr::Rsp)=sp+8;state.rep_compare={};
                    return D3D11StreamStep::Done;
                }
            }
        }
        return D3D11StreamStep::Continue;
    }
    if(kind==D3D11StreamClass::GetData){
        if(const auto found=stream.pending.find(state.reg(Gpr::Rdx));found!=stream.pending.end() && stream.tail.load(std::memory_order_acquire)<found->second){
            // 尚未處理到這個查詢的 End：回 S_FALSE。讀返回位址要持映射鎖；故障時走同步路徑。
            bool done=false;
            {
                const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
                try{const WindowsCall arg(state,memory,*descriptor);arg.return_to(state,1);done=true;}
                catch(const MemoryFault&){}catch(const HostCallFault&){}
            }
            if(done){state.rep_compare={};return D3D11StreamStep::Done;}
            return sync();
        }
        return D3D11StreamStep::Continue;
    }
    if(kind==D3D11StreamClass::GetTargets){
        if(const auto presents=stream.foreign_presents.load(std::memory_order_acquire);presents!=stream.foreign_presents_seen){stream.foreign_presents_seen=presents;stream.shadow_valid=false;}
        if(stream.shadow_valid){
            bool done=false;
            {
                const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
                std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
                try{done=d3d11_stream_get_targets(state,memory,*descriptor);}
                catch(const MemoryFault&){}catch(const HostCallFault&){}
            }
            if(done){state.rep_compare={};return D3D11StreamStep::Done;}
        }
        return sync();
    }
    // 環滿：不持鎖等一個空位，不退回同步（同步要等整段積壓，還會打亂節奏）。多等一些，避免每排一筆就和串流執行緒搶一次快取線。
    const auto head=stream.head.load(std::memory_order_relaxed);
    if(head-stream.cached_tail>=stream.slots){
        stream.cached_tail=stream.tail.load(std::memory_order_acquire);
        if(head-stream.cached_tail>=stream.slots){
            const auto started=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
            stream.full_waits.store(stream.full_waits.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
            // 等出八分之一的空位再繼續：只等 64 格時生產端（尤其核心入口）每排幾十筆就與串流執行緒搶一次 tail 的快取線。
            d3d11_stream_wait(stream,head-stream.slots+stream.slots/8);
            stream.full_ns.store(stream.full_ns.load(std::memory_order_relaxed)+clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-started,std::memory_order_relaxed);
            stream.cached_tail=stream.tail.load(std::memory_order_acquire);
        }
    }
    stream.page_generation=memory.native_borrow_generation();
    if(kind==D3D11StreamClass::Unmap && !static_cast<std::uint32_t>(state.reg(Gpr::R8))){
        if(auto* const found=stream.front_maps.find(state.reg(Gpr::Rdx));found && found->mapped){
            const auto sp=state.reg(Gpr::Rsp);std::uint64_t return_target=0;
            if(!d3d11_stream_read(stream,memory,sp,&return_target,8,false)){
                const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
                (void)d3d11_stream_read(stream,memory,sp,&return_target,8,true);
            }
            // 快照區滿：等串流執行緒消化（與環滿相同，不持鎖；全停要等全部 worker 停下才會暫停串流執行緒，不會互等）。
            std::optional<std::uint64_t> at;
            for(unsigned spins=0;!(at=d3d11_stream_snapshot_alloc(stream,found->size));++spins){
                if(stream.failed.load(std::memory_order_relaxed))return D3D11StreamStep::Refuse;
                if(spins<4096){d3d11_stream_pause_cpu();continue;}
                host_backoff(spins-4096);
            }
            auto* const copy_to=stream.snapshot.get()+*at;
            if(!d3d11_stream_read(stream,memory,found->pointer,copy_to,found->size,false)){
                const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
                (void)d3d11_stream_read(stream,memory,found->pointer,copy_to,found->size,true);
            }
            auto& entry=stream.entries[head&(stream.slots-1)];
            entry.service=descriptor;entry.rip=state.rip.value;entry.rcx=state.reg(Gpr::Rcx);entry.rdx=state.reg(Gpr::Rdx);entry.r8=0;entry.r9=0;entry.rsp=0;entry.arena_end=stream.arena_head;
            entry.snapshot_at=*at;entry.snapshot_size=found->size;entry.snapshot_end=stream.snapshot_head;entry.present=false;
            found->mapped=0;
            state.rip=GuestAddress{return_target};state.reg(Gpr::Rax)=0;state.reg(Gpr::Rsp)=sp+8;state.rep_compare={};
            stream.head.store(head+1,std::memory_order_seq_cst);
            if(stream.sleeping.load(std::memory_order_seq_cst)){stream.sleeping.store(0,std::memory_order_seq_cst);stream.sleeping.notify_one();}
            stream.enqueued.store(stream.enqueued.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
            stream.front_unmaps_taken.store(stream.front_unmaps_taken.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
            front_done();
            return D3D11StreamStep::Done;
        }
    }
    if(const auto epoch=stream.update_epoch.load(std::memory_order_acquire);epoch!=stream.update_epoch_seen){stream.update_widths.clear();stream.update_epoch_seen=epoch;}
    // 更新緩衝的大小：快取命中時不取任何鎖。區域超出範圍或空的交回同步路徑（錯誤回報與 no-op 語義都在那裡）。
    const auto update_size=[&](std::uint32_t width,std::size_t& bytes,const bool locked)->std::optional<bool> {
        std::uint32_t first=0,last=width;
        if(const auto box=state.reg(Gpr::R9)){
            std::array<std::uint32_t,6> values{};
            if(!d3d11_stream_read(stream,memory,box,values.data(),24,locked))return std::nullopt;
            first=values[0];last=values[3];
        }
        if(first>=last || last>width)return false;
        bytes=last-first;return true;
    };
    std::size_t update_bytes=0;bool lock_free=true,eligible=true;
    if(kind==D3D11StreamClass::Update){
        const auto cached=static_cast<std::uint32_t>(state.reg(Gpr::R8))?stream.update_widths.end():stream.update_widths.find(state.reg(Gpr::Rdx));
        if(cached==stream.update_widths.end())lock_free=false;
        else if(const auto sized=update_size(cached->second,update_bytes,false);!sized)lock_free=false;
        else eligible=*sized;
    }else if(kind==D3D11StreamClass::Unmap || kind==D3D11StreamClass::Copy)lock_free=false;
    if(!eligible)return sync();
    if(lock_free){
        const auto queued=d3d11_stream_enqueue(stream,state,memory,*descriptor,kind,update_bytes,false);
        if(queued==D3D11StreamQueued::Done){state.rep_compare={};scalar_done();return D3D11StreamStep::Done;}
        if(queued==D3D11StreamQueued::Reject){stream.rejected.store(stream.rejected.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);return sync();}
    }
    // 頁快取沒命中或要看物件狀態：持共用映射鎖重來（順便填快取）；故障時放棄這一槽，走同步路徑。
    bool done=false;
    {
        const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
        try{
            stream.locked_enqueues.store(stream.locked_enqueues.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
            if(kind==D3D11StreamClass::Update || kind==D3D11StreamClass::Unmap || kind==D3D11StreamClass::Copy){
                // 這幾種要看物件狀態（持久映射、緩衝大小），持圖形鎖核對；資格與大小之外不必，但很短，一起持鎖比較單純。
                std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
                std::uint32_t width=0;
                eligible=d3d11_stream_object_eligible(state,memory,*descriptor,kind==D3D11StreamClass::Update,width);
                if(eligible && kind==D3D11StreamClass::Update && !width){
                    const auto texture=d3d11_->objects.find_fast(state.reg(Gpr::Rdx));
                    update_bytes=d3d11_stream_texture_update_bytes(texture->second.identity->resource->desc,memory,WindowsCall(state,memory,*descriptor));
                    eligible=update_bytes!=0;
                }else if(eligible && kind==D3D11StreamClass::Update){
                    const auto sized=update_size(width,update_bytes,true);
                    eligible=sized && *sized;
                    if(eligible && !static_cast<std::uint32_t>(state.reg(Gpr::R8)))stream.update_widths[state.reg(Gpr::Rdx)]=width;
                }
            }
            if(eligible)done=d3d11_stream_enqueue(stream,state,memory,*descriptor,kind,update_bytes,true)==D3D11StreamQueued::Done;
        }
        catch(const MemoryFault&){}catch(const HostCallFault&){}
    }
    if(done){state.rep_compare={};scalar_done();return D3D11StreamStep::Done;}
    stream.rejected.store(stream.rejected.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
    // 非持久的 Unmap 交給協調者本地路徑（要釋放 heap）；與 Map 相同只等同一資源上排隊的命令，不等整條佇列。
    if(kind==D3D11StreamClass::Unmap){
        if(const auto found=stream.pending.find(state.reg(Gpr::Rdx));found!=stream.pending.end()){const auto target=found->second;producer.release();d3d11_stream_wait(stream,target);}
        return D3D11StreamStep::Continue;
    }
    return sync();
}
// Present 能否交給串流執行緒：本機視窗的交換鏈（遠端串流要在協調者發布）、後緩衝已建立。呼叫端持映射共用鎖與圖形鎖。
bool WindowsServices::d3d11_stream_present_eligible(const GuestState& state) const {
    if(!d3d11_)return false;
    const auto found=d3d11_->objects.find_fast(state.reg(Gpr::Rcx));
    if(found==d3d11_->objects.end() || found->second.kind!=Kind::SwapChain || !found->second.identity)return false;
    const auto& swap=*found->second.identity;
    // 可等待交換鏈的號誌和完成通知由協調者維護，不能在繪圖串流內改動客體 handle。
    if(swap.swap_fields->presentation && (swap.swap_fields->presentation->waitable || swap.swap_fields->presentation->cropped))return false;
    if(swap.api10 || !swap.native || !gui_.windows.contains(swap.window) || !swap.bindings.contains("Backbuffers"))return false;
    const auto device=d3d11_->objects.find_fast(swap.device);
    return device!=d3d11_->objects.end() && device->second.identity && device->second.identity->native;
}
// 長幀診斷：X64ARM_TRACE_STALLS=<毫秒門檻>（未設定時關閉）時，串流執行緒單次等鎖或持鎖處理一筆命令超過門檻就輸出一行，格式與 slow_service 相同。
static std::uint64_t d3d11_stream_stall_ns(){
    static const std::uint64_t value=[]()->std::uint64_t{const auto* text=std::getenv("X64ARM_TRACE_STALLS");
        return text?std::max<std::uint64_t>(1,std::strtoull(text,nullptr,10))*1000000:0;}();
    return value;
}
static void d3d11_stream_stall(const char* phase,std::string_view symbol,std::uint64_t started){
    if(!started)return;
    const auto elapsed=clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-started;if(elapsed<d3d11_stream_stall_ns())return;
    const auto now=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::fprintf(stderr,"slow_service pid=%d thread=0 duration_us=%llu end_unix_us=%lld name=stall:stream_%s:%.*s\n",static_cast<int>(::getpid()),
        static_cast<unsigned long long>(elapsed/1000),static_cast<long long>(now),phase,static_cast<int>(symbol.size()),symbol.data());
}
// 串流執行緒在不持鎖、也不擋全停的情況下等待（放下 busy）；結束後若正在全停就等它結束才繼續。等待期間不可碰客體記憶體。
template<class Work> static void d3d11_stream_outside_busy(D3D11CommandStream& stream,const Work& work){
    stream.busy.store(0,std::memory_order_seq_cst);
    std::exception_ptr work_failure;
    try{work();}catch(...){work_failure=std::current_exception();}
    for(;;){
        stream.busy.store(1,std::memory_order_seq_cst);
        if(!stream.paused.load(std::memory_order_seq_cst) || stream.stopping.load(std::memory_order_acquire))break;
        stream.busy.store(0,std::memory_order_seq_cst);
        stream.paused.wait(1,std::memory_order_acquire);
    }
    if(work_failure)std::rethrow_exception(work_failure);
}
// 繪製取鎖之前先等下一份繪製狀態快取用完。原本在圖形鎖內等：命令執行緒停在管線編譯（每條數十毫秒）時，其他執行緒建立檢視、
// 輸入佈局等不相干的呼叫都卡在這把鎖，在全停中執行的還會讓整個客體停住。快取只由這條執行緒輪替，不必持鎖讀取。
// 命令執行緒停在編譯時改插入新的一份繼續排入，它才看得到更後面的繪製，能把那些管線一起送去編譯。
void WindowsServices::d3d11_stream_prepare_draw(D3D11CommandStream& stream,const std::uint64_t context_pointer){
    auto context=stream.draw_context_pointer==context_pointer?stream.draw_context.lock():nullptr;
    if(!context){
        std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
        const auto found=d3d11_->objects.find_fast(context_pointer);
        if(found==d3d11_->objects.end() || !found->second.identity)return;
        context=found->second.identity;stream.draw_context=context;stream.draw_context_pointer=context_pointer;
    }
    if(!context->native || !context->pipeline || context->context_type)return;
    auto& ring=context->pipeline->draw_caches;if(ring.empty())return;
    const auto next=(context->pipeline->draw_slot+1)%ring.size();
    auto& native=*context->native;const auto ticket=ring[next]?ring[next]->ticket:0;
    if(native.graphics_reached(ticket))return;
    const auto from=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    const auto count=[](auto& value,std::uint64_t amount){value.store(value.load(std::memory_order_relaxed)+amount,std::memory_order_relaxed);};
    bool reached=true;const bool burst=ring.size()<d3d11_draw_cache_burst();
    // 同一份已等過一次仍未用完：命令執行緒還沒開始跑，不必每次繪製都再自旋。
    if(burst && ticket==stream.draw_stall_ticket)reached=false;
    else d3d11_stream_outside_busy(stream,[&]{reached=native.graphics_wait(ticket,!burst);});
    count(stream.draw_waits,1);count(stream.draw_wait_ns,clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-from);
    if(reached)return;
    stream.draw_stall_ticket=ticket;count(stream.draw_expansions,1);
    if(ring.size()<d3d11_draw_cache_limit())ring.insert(ring.begin()+static_cast<std::ptrdiff_t>(next),nullptr);
    else d3d11_stream_outside_busy(stream,[&]{native.graphics_sync_until(ticket);});
}
// 編譯停頓期間多配置的繪製狀態快取：命令執行緒已用完的逐次收回（每次呈現最多 32 份），回到平時份數。呼叫端持圖形鎖。
static void d3d11_stream_trim_draws(D3D11CommandStream& stream){
    const auto context=stream.draw_context.lock();
    if(!context || !context->native || !context->pipeline)return;
    auto& ring=context->pipeline->draw_caches;auto& current=context->pipeline->draw_slot;
    // 平時擴充的份數多半下一幀還會用到，每次只收回一份，不反覆配置；編譯停頓時多出的大量份數才快速收回。
    const auto limit=ring.size()>std::max(d3d11_draw_cache_burst(),d3d11_draw_cache_count())?32U:1U;
    for(unsigned n=0;n<limit && ring.size()>d3d11_draw_cache_count();++n){
        const auto next=(current+1)%ring.size();
        if(ring[next] && !context->native->graphics_reached(ring[next]->ticket))return;
        ring.erase(ring.begin()+static_cast<std::ptrdiff_t>(next));if(next<current)--current;
    }
}
// 串流執行緒處理 Present 之前：等顯示緩衝與上一個呈現時不持鎖（等待可能到一次垂直同步），也不擋全停。顯示緩衝約兩幀後照舊往下走。
void WindowsServices::d3d11_stream_prepare_present(D3D11CommandStream& stream,const std::uint64_t swap_pointer){
    std::shared_ptr<NativeOpenGlContext> swap;
    {
        std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
        if(const auto found=d3d11_->objects.find_fast(swap_pointer);found!=d3d11_->objects.end() && found->second.identity)swap=found->second.identity->native;
        d3d11_stream_trim_draws(stream);
    }
    if(!swap)return;
    const auto outside_busy=[&](const auto& work){d3d11_stream_outside_busy(stream,work);};
    const auto deadline=clock_gettime_nsec_np(CLOCK_UPTIME_RAW)+40000000;
    while(!swap->graphics_present_ready() && clock_gettime_nsec_np(CLOCK_UPTIME_RAW)<deadline && !stream.stopping.load(std::memory_order_acquire))
        outside_busy([]{std::this_thread::sleep_for(std::chrono::microseconds(100));});
    const auto ready_at=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    stream.present_ready_ns.store(stream.present_ready_ns.load(std::memory_order_relaxed)+ready_at-(deadline-40000000),std::memory_order_relaxed);
    // 命令執行緒上最多一個呈現：GPU 跟不上時由這裡擋住，客體最多領先一幀。
    while(stream.presents_done->load(std::memory_order_acquire)<stream.presents_posted && !stream.stopping.load(std::memory_order_acquire))
        outside_busy([]{std::this_thread::sleep_for(std::chrono::microseconds(50));});
    stream.present_wait_ns.store(stream.present_wait_ns.load(std::memory_order_relaxed)+clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-ready_at,std::memory_order_relaxed);
}
// 串流執行緒把整段呈現投遞給命令執行緒，依序接在前面的繪製之後。
template<class Work>
void WindowsServices::d3d11_stream_post_present(const std::shared_ptr<NativeOpenGlContext>& producer,Work work){
    auto& stream=*d3d11_stream_;
    ++stream.presents_posted;stream.present_producer=producer;
    producer->graphics_post([work=std::move(work),done=stream.presents_done](NativeGraphics&){
        struct Done {std::atomic<std::uint64_t>& value;~Done(){value.fetch_add(1,std::memory_order_release);}} finished{*done};
        work();
    });
}
// OMGetRenderTargets 由影子回答：與 get_views 相同，每個傳回的介面都加一次參照。呼叫端持映射共用鎖與圖形鎖。
bool WindowsServices::d3d11_stream_get_targets(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    auto& stream=*d3d11_stream_;
    if(!d3d11_ || !runtime_.network.external_io || !d3d11_local_eligible(state,memory,service))return false;
    const WindowsCall arg(state,memory,service);
    const auto count=static_cast<std::uint32_t>(arg(1));const auto targets=arg(2),depth=arg(3);
    if(count>8)return false;
    // 共用映射鎖下不能做寫入時複製；輸出落在這種頁就走同步路徑。
    const auto writable=[&](std::uint64_t address,std::size_t bytes){return !memory.is_copy_on_write(GuestAddress{address}) && !memory.is_copy_on_write(GuestAddress{address+bytes-1});};
    if((targets && count && !writable(targets,std::size_t{count}*8)) || (depth && !writable(depth,8)))return false;
    const auto add=[&](std::uint64_t pointer){
        if(!pointer)return true;
        const auto found=d3d11_->objects.find_fast(pointer);
        return found!=d3d11_->objects.end() && found->second.identity && adjust_references(memory,*found->second.identity,true).has_value();
    };
    // 先核對全部物件都存在才開始加參照：中途失敗不能留下多的參照。
    const auto exists=[&](std::uint64_t pointer){
        if(!pointer)return true;
        const auto found=d3d11_->objects.find_fast(pointer);
        return found!=d3d11_->objects.end() && found->second.identity;
    };
    if(targets)for(std::uint32_t i=0;i<count;++i)if(!exists(stream.shadow_targets[i]))return false;
    if(depth && !exists(stream.shadow_depth))return false;
    if(targets)for(std::uint32_t i=0;i<count;++i){if(!add(stream.shadow_targets[i]))throw HostCallFault("D3D11 物件引用計數溢位");memory.store(GuestAddress{targets+i*8},64,stream.shadow_targets[i]);}
    if(depth){if(!add(stream.shadow_depth))throw HostCallFault("D3D11 物件引用計數溢位");memory.store(GuestAddress{depth},64,stream.shadow_depth);}
    arg.return_to(state,0);
    return true;
}
// COM Release：非最後一次與 invoke_d3d11 前置路徑相同，只改計數，回傳 1。最後一次且物件可以交給串流執行緒銷毀（與 worker 相同進延後清單）回傳 2；其他情況回傳 0。
// 裝置、內容與交換鏈的銷毀要走完整服務。呼叫端持映射共用鎖與圖形鎖。
unsigned WindowsServices::d3d11_stream_release(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& descriptor){
    if(!d3d11_ || !runtime_.network.external_io)return 0;
    const WindowsCall arg(state,memory,descriptor);
    const auto found=d3d11_->objects.find_fast(arg(0));
    if(found==d3d11_->objects.end() || !found->second.identity)return 0;
    const auto& id=*found->second.identity;
    if(const auto count=adjust_references(memory,id,false,1)){arg.return_to(state,*count);return 1;}
    switch(found->second.kind){
    case Kind::Texture:case Kind::BufferObject:case Kind::Texture1D:case Kind::Texture3D:
    case Kind::ShaderResource:case Kind::Unordered:case Kind::RenderTarget:case Kind::DepthView:
    case Kind::VertexShader:case Kind::PixelShader:case Kind::ComputeShader:case Kind::GeometryShader:case Kind::HullShader:case Kind::DomainShader:
    case Kind::Layout:case Kind::Blend:case Kind::DepthState:case Kind::Raster:case Kind::Sampler:case Kind::Query:break;
    default:return 0;
    }
    return reference_count(memory,id)==1?2U:0U;
}
// Update／Unmap／Copy 的資格：與 worker 上同步執行相同（d3d11_local_eligible），另外 Update 只收緩衝（來源大小不必套用貼圖的列距規則）。呼叫端持映射共用鎖與圖形鎖。
bool WindowsServices::d3d11_stream_object_eligible(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service,const bool update,std::uint32_t& width){
    if(!d3d11_ || !d3d11_local_eligible(state,memory,service))return false;
    if(!update)return true;
    const WindowsCall arg(state,memory,service);
    const auto found=d3d11_->objects.find_fast(arg(1));
    if(found==d3d11_->objects.end() || !found->second.identity || !found->second.identity->resource)return false;
    const auto& id=*found->second.identity;const auto& desc=id.resource->desc;
    if(id.subresource_maps.contains(static_cast<std::uint32_t>(arg(2))))return false;
    width=desc.dimension==1?desc.width:0; // 0：貼圖，資料大小另由 d3d11_stream_texture_update_bytes 計算。
    return desc.dimension==1 || (desc.samples==1 && !(desc.bind&0x40U));
}
// 在 worker 同步路徑成功之後、持映射共用鎖與圖形鎖時呼叫。完整服務會清除擁有者，下一個呼叫者重新認領。
void WindowsServices::d3d11_stream_claim(GuestMemory& memory,std::uint64_t context,std::uint64_t teb){
    auto& stream=*d3d11_stream_;
    if(stream.context.load(std::memory_order_relaxed) || !d3d11_ || parallel_workers()<2)return;
    const auto found=d3d11_->objects.find(context);
    if(found==d3d11_->objects.end() || found->second.kind!=Kind::Context || !found->second.identity)return;
    const auto& id=*found->second.identity;
    if(id.kind!=Kind::Context || id.context_type || id.api10 || id.weak_bindings || !id.native)return;
    const auto device=id.device?d3d11_->objects.find(id.device):found;
    if(device==d3d11_->objects.end() || !device->second.identity || (device->second.identity->protected_threads && device->second.identity->lock_address))return;
    if(!stream.started.load(std::memory_order_relaxed) && !d3d11_stream_spawn(stream,[this,&memory,&stream]{d3d11_stream_loop(memory,stream);}))return;
    stream.pending.clear();stream.shadow_valid=false;
    for(auto& stage:stream.constant_bindings)stage.valid=0;
    // 同一執行緒重新認領（完整服務會清除擁有者）沿用快取；換人就清空，這張表是擁有者私有。
    // 共用生產者模式的表不屬於特定執行緒，內容換了才清空。
    if((!stream.shared.load(std::memory_order_relaxed) && stream.front_owner!=teb) || stream.front_context!=context){stream.front_maps.clear();stream.front_owner=teb;stream.front_context=context;}
    // 共用生產者模式：沒有固定擁有者，owner 留 0（生產端的鎖）。請求在這裡生效是安全的：原擁有者已被完整服務清除。
    if(!x86_ && stream.share_request.load(std::memory_order_relaxed))stream.shared.store(true,std::memory_order_release);
    // 共用模式下 owner 此時已是 0（完整服務清除擁有者時寫入）；這裡不再寫，免得蓋掉內容一公開就取得鎖的生產者。
    if(!stream.shared.load(std::memory_order_relaxed))stream.owner.store(teb,std::memory_order_relaxed);
    stream.context.store(context,std::memory_order_release);
}
// 重播端可以不經完整分派的方法，依服務描述元索引。X64ARM_D3D11_STREAM_DIRECT=0 全部走完整分派；
// X64ARM_D3D11_STREAM_DIRECT_UPDATE=0、X64ARM_D3D11_STREAM_DIRECT_STATE=0 只關閉緩衝更新、狀態設定與繪製。
struct D3D11StreamDirect {
    enum Kind:std::uint8_t {None,Update,Setter,Draw} kind{};
    D3D11SetterMethod setter;D3D11DrawMethod draw{D3D11DrawMethod::None};
};
static std::span<const D3D11StreamDirect> d3d11_stream_direct_methods(){
    static const auto table=[] {
        const auto off=[](const char* name){const auto* value=std::getenv(name);return value && std::string_view(value)=="0";};
        std::vector<D3D11StreamDirect> value;
        if(off("X64ARM_D3D11_STREAM_DIRECT") || off("X64ARM_D3D11_FRONT_PATH"))return value;
        const bool updates=!off("X64ARM_D3D11_STREAM_DIRECT_UPDATE"),states=!off("X64ARM_D3D11_STREAM_DIRECT_STATE");
        const bool setters=states && !off("X64ARM_D3D11_SETTER_FRONT_PATH"),draws=states && !off("X64ARM_D3D11_DRAW_FRONT_PATH");
        const auto descriptors=runtime_service_descriptors();value.resize(descriptors.size());
        for(std::size_t i=0;i<descriptors.size();++i){
            if(descriptors[i].family!="internal-d3d11")continue;
            const auto setter=d3d11_setter_method(descriptors[i].symbol);const auto draw=d3d11_draw_method(descriptors[i].symbol);
            if(updates && descriptors[i].symbol=="UpdateSubresource")value[i].kind=D3D11StreamDirect::Update;
            else if(setters && setter.kind!=D3D11Setter::None)value[i]={D3D11StreamDirect::Setter,setter,D3D11DrawMethod::None};
            else if(draws && draw!=D3D11DrawMethod::None)value[i]={D3D11StreamDirect::Draw,{},draw};
        }
        return value;
    }();
    return table;
}
namespace detail {const char* vcpu_sample_path() noexcept;void vcpu_sample_register_named(unsigned) noexcept;}
void WindowsServices::d3d11_stream_loop(GuestMemory& memory,D3D11CommandStream& stream){
    pthread_setname_np(stream.secondary?"x64arm.d3d11.record":"x64arm.d3d11.stream");pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
    if(detail::vcpu_sample_path() && !stream.secondary)detail::vcpu_sample_register_named(61); // 診斷取樣（X64ARM_TRACE_VCPU_SAMPLES）
    graphics_local()=true; // 與 worker 本地服務相同：最後一次釋放進延後清單，不配置或釋放 heap。
    d3d11_on_stream_thread=!stream.secondary;d3d11_stream_current=&stream;
    const auto synthetic_storage=std::make_unique<GuestState>();
    auto& synthetic=*synthetic_storage;
    std::uint64_t tail=0,head=0;
    std::uint64_t ticks_per_20us=0;
    const auto direct_methods=d3d11_stream_direct_methods();
    const auto* const descriptors=runtime_service_descriptors().data();
    auto& front_exception=d3d11_front_exception;
#if defined(__aarch64__)
    {std::uint64_t frequency=0;asm volatile("mrs %0, cntfrq_el0":"=r"(frequency));ticks_per_20us=frequency/50000U;}
#endif
    const auto ticks=[]{std::uint64_t now=0;
#if defined(__aarch64__)
        asm volatile("mrs %0, cntvct_el0":"=r"(now));
#else
        now=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#endif
        return now;};
    if(!ticks_per_20us)ticks_per_20us=20000;
    for(;;){
        // 平均每 1 µs 一筆，睡眠的喚醒延遲會吃掉效益：先短暫自旋（約 20 µs），有上限遊戲閒置時才睡。
        if(head==tail){
            head=stream.head.load(std::memory_order_acquire);
            if(head==tail && !stream.foreign_ready.load(std::memory_order_acquire)){
                if(stream.stopping.load(std::memory_order_acquire))return;
                const auto until=ticks()+ticks_per_20us;
                while((head=stream.head.load(std::memory_order_acquire))==tail && !stream.foreign_ready.load(std::memory_order_acquire) && ticks()<until)d3d11_stream_pause_cpu();
                if(head==tail && !stream.foreign_ready.load(std::memory_order_acquire)){
                    const auto idle_started=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
                    stream.sleeping.store(1,std::memory_order_seq_cst);
                    if(d3d11_stream_relaxed_publish()){
                        // 生產端不做 Dekker 往返：以短間隔輪詢，最多延遲一個間隔。
                        while(stream.head.load(std::memory_order_acquire)==tail && !stream.foreign_ready.load(std::memory_order_acquire) && !stream.stopping.load(std::memory_order_acquire))
                            std::this_thread::sleep_for(std::chrono::microseconds(50));
                    }else if(stream.head.load(std::memory_order_seq_cst)==tail && !stream.foreign_ready.load(std::memory_order_seq_cst) && !stream.stopping.load(std::memory_order_seq_cst))stream.sleeping.wait(1,std::memory_order_seq_cst);
                    stream.sleeping.store(0,std::memory_order_seq_cst);
                    stream.idle_ns.store(stream.idle_ns.load(std::memory_order_relaxed)+clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-idle_started,std::memory_order_relaxed);
                    continue;
                }
            }
        }
        // 全停（Dekker）：先公告正在處理再看暫停旗標；暫停者先設旗標再等 busy 歸零。一次處理一小批，暫停最多多等幾筆。
        stream.busy.store(1,std::memory_order_seq_cst);
        if(stream.paused.load(std::memory_order_seq_cst)){
            stream.busy.store(0,std::memory_order_seq_cst);
            const auto paused_started=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
            const auto until=ticks()+ticks_per_20us;
            while(stream.paused.load(std::memory_order_acquire) && ticks()<until)d3d11_stream_pause_cpu();
            if(stream.paused.load(std::memory_order_acquire) && !stream.stopping.load(std::memory_order_acquire))stream.paused.wait(1,std::memory_order_acquire);
            stream.paused_ns.store(stream.paused_ns.load(std::memory_order_relaxed)+clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-paused_started,std::memory_order_relaxed);
            continue;
        }
        // 每批一層：這條執行緒活到程式結束，執行方法時產生的 Metal 暫時物件在回報離開（busy 歸零）之前釋放。
        detail::AutoreleaseScope release_pool;
        // 整批上鎖：連續的非繪製命令共用一次映射共用鎖與圖形鎖（鎖序不變：映射 → 圖形），不再每筆各取放一次。
        // 重播執行緒是 4 vCPU 下滿載的一段（地熱谷每幀約 2.7 萬筆、閒置 0.26 ms，繪製執行緒每幀卡在環滿 3.9 ms），每筆兩把鎖約占它 14%。
        // 繪製與呈現照舊逐筆上鎖（繪製要能提早放開映射鎖、呈現的前置不可持鎖）；有人等圖形鎖、有寫者或全停要求時立刻放開。
        // X64ARM_D3D11_STREAM_BATCH_LOCKS=0 改回逐筆上鎖。
        static const bool batch_locks=[] {const auto* value=std::getenv("X64ARM_D3D11_STREAM_BATCH_LOCKS");return !value || std::string_view(value)!="0";}();
        std::shared_lock<detail::ParallelMappingLock> outer_mapping(detail::parallel_mapping_mutex(),std::defer_lock);
        std::unique_lock<GraphicsMutex> outer_graphics(graphics_mutex(),std::defer_lock);
        const auto release_outer=[&]{if(outer_graphics.owns_lock())outer_graphics.unlock();if(outer_mapping.owns_lock())outer_mapping.unlock();};
        const auto execute=[&](const D3D11CommandStream::Entry& entry){
            if(stream.failed.load(std::memory_order_relaxed))return;
            // 抽樣模式只分帳客體 worker 的同步呼叫，串流重播不混入其母體。
            const bool count_replay=service_counts_enabled_ && !worker_service_sample_bits_;
            if(entry.snapshot_at!=UINT64_MAX){
                // 前端路徑的 Unmap：內容已在快照區，不讀客體記憶體、不改對應狀態。
                const auto started=count_replay?clock_gettime_nsec_np(CLOCK_UPTIME_RAW):0;
                try{
                    std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);if(!outer_graphics.owns_lock())lock_graphics(graphics_lock);
                    const auto context=d3d11_->objects.find_fast(entry.rcx);const auto resource=d3d11_->objects.find_fast(entry.rdx);
                    if(context==d3d11_->objects.end() || resource==d3d11_->objects.end() || !resource->second.identity->resource)throw HostCallFault("D3D11 命令串流的 Unmap 物件已不存在");
                    const auto& target=resource->second.identity->resource;
                    ++d3d11_->unmap_calls[4];d3d11_->unmap_bytes[4]+=entry.snapshot_size;
                    context->second.identity->native->graphics_write_bytes(target,std::span<const std::uint8_t>(stream.snapshot.get()+entry.snapshot_at,entry.snapshot_size),true);
                }catch(...){
                    stream.failure=std::current_exception();
                    stream.failed.store(true,std::memory_order_release);
                }
                if(count_replay){const auto elapsed=clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-started;std::lock_guard lock(*worker_service_counts_mutex_);auto& count=worker_service_counts_[entry.rip];++count.calls;count.ns+=elapsed;}
                return;
            }
                synthetic.reg(Gpr::Rcx)=entry.rcx;synthetic.reg(Gpr::Rdx)=entry.rdx;synthetic.reg(Gpr::R8)=entry.r8;synthetic.reg(Gpr::R9)=entry.r9;
                synthetic.reg(Gpr::Rsp)=entry.rsp;synthetic.rip=GuestAddress{entry.rip};
                for(unsigned i=0;i<4;++i)synthetic.xmm[3][i]=entry.xmm3[i];
                const auto started=count_replay?clock_gettime_nsec_np(CLOCK_UPTIME_RAW):0;
                try{
                    const auto stall_clock=[]{return d3d11_stream_stall_ns()?clock_gettime_nsec_np(CLOCK_UPTIME_RAW):std::uint64_t{};};
                    auto phase=stall_clock();
                    if(entry.present)d3d11_stream_prepare_present(stream,entry.rcx);
                    else if(entry.service->symbol.front()=='D' && !outer_graphics.owns_lock() && !outer_mapping.owns_lock())d3d11_stream_prepare_draw(stream,entry.rcx);
                    d3d11_stream_stall("prepare",entry.service->symbol,phase);phase=stall_clock();
                    std::shared_lock<detail::ParallelMappingLock> mapping_guard(detail::parallel_mapping_mutex(),std::defer_lock);
                    if(!outer_mapping.owns_lock())mapping_guard.lock();
                    std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);if(!outer_graphics.owns_lock())lock_graphics(graphics_lock);
                    d3d11_stream_stall("lock",entry.service->symbol,phase);phase=stall_clock();
                    struct HoldScope {std::string_view symbol;std::uint64_t started;~HoldScope(){d3d11_stream_stall("hold",symbol,started);}} hold_scope{entry.service->symbol,phase};
                    // 次要環：擁有者同步路徑錄下的命令（標記＝當時的 head）排在序號相同的這一筆之前。
                    if(stream.side_pending.load(std::memory_order_relaxed)){
                        const auto owner_context=d3d11_->objects.find_fast(entry.rcx);
                        if(owner_context!=d3d11_->objects.end() && owner_context->second.identity){
                            auto& identity=*owner_context->second.identity;
                            while(!identity.context_fields->side_commands.empty() && identity.context_fields->side_commands.front().first<=tail){
                                identity.commands.push_back(std::move(identity.context_fields->side_commands.front().second));identity.context_fields->side_commands.pop_front();
                            }
                            if(identity.context_fields->side_commands.empty())stream.side_pending.store(0,std::memory_order_relaxed);
                        }else stream.side_pending.store(0,std::memory_order_relaxed);
                    }
                    const bool may_release_mapping=entry.service->symbol.front()=='D';
                    struct GuardScope {bool set;~GuardScope(){if(set)detail::d3d11_worker_mapping_guard()=nullptr;}} guard_scope{may_release_mapping};
                    if(may_release_mapping)detail::d3d11_worker_mapping_guard()=&mapping_guard;
                    try{
                        if(invoke_d3d11(synthetic,memory,*entry.service))throw HostCallFault("D3D11 命令串流的方法意外終止客體");
                    }catch(const detail::D3D11RelockMapping&){
                        detail::d3d11_worker_mapping_guard()=nullptr;
                        graphics_lock.unlock();mapping_guard.lock();lock_graphics(graphics_lock);
                        if(invoke_d3d11(synthetic,memory,*entry.service))throw HostCallFault("D3D11 命令串流的方法意外終止客體");
                    }
                }catch(const MemoryFault&){
                    // 槽內的參數都已複製，這裡的故障不屬於任何客體呼叫點；不派送成客體存取違規。
                    stream.failure=std::make_exception_ptr(HostCallFault("D3D11 命令串流讀取參數故障："+std::string(entry.service->symbol)));
                    stream.failed.store(true,std::memory_order_release);
                }catch(...){
                    stream.failure=std::current_exception();
                    stream.failed.store(true,std::memory_order_release);
                }
                if(count_replay){const auto elapsed=clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-started;std::lock_guard lock(*worker_service_counts_mutex_);auto& count=worker_service_counts_[entry.rip];++count.calls;count.ns+=elapsed;}
        };
        // 狀態設定、繪製與緩衝更新：參數與陣列都已在命令槽或共用區，直接交給前置路徑，不必建立合成框架、經完整分派再查客體記憶體。
        // 這幾類合計每幀可達數萬次。呼叫端持兩把外層鎖；回傳 false（資格不符、前置路徑拋出例外、快照還不能重用）時照一般流程重來。
        const auto execute_direct=[&](const D3D11CommandStream::Entry& entry,const D3D11StreamDirect& method)->bool{
            if(stream.failed.load(std::memory_order_relaxed) || stream.side_pending.load(std::memory_order_relaxed) || front_exception ||
               (service_counts_enabled_ && !worker_service_sample_bits_) || !runtime_.network.external_io || dxgi_guest_layers())return false;
            const auto bytes=[&](std::uint64_t at,std::size_t size)->std::span<const std::uint8_t>{
                if(at-stream.guest_base<D3D11CommandStream::mapped_bytes && size<=D3D11CommandStream::mapped_bytes-(at-stream.guest_base))return {stream.host_base+(at-stream.guest_base),size};
                if(at-stream.arena_base<D3D11CommandStream::arena_bytes && size<=D3D11CommandStream::arena_bytes-(at-stream.arena_base))return {stream.arena_host+(at-stream.arena_base),size};
                return {};
            };
            const auto load=[&](std::uint64_t at,std::uint8_t bits)->std::uint64_t{
                const auto source=bytes(at,bits/8);if(source.empty())return memory.load(GuestAddress{at},bits);
                std::uint64_t value=0;std::memcpy(&value,source.data(),source.size());return value;
            };
            const auto argument=[&](unsigned index)->std::uint64_t{
                switch(index){case 0:return entry.rcx;case 1:return entry.rdx;case 2:return entry.r8;case 3:return entry.r9;default:break;}
                return x86_?load(entry.rsp+4+index*4U,32):load(entry.rsp+40+(index-4U)*8U,64);
            };
            auto& bridge=*d3d11_;
            switch(method.kind){
            case D3D11StreamDirect::Update:return d3d11_update_front_path(bridge,bytes,std::array{entry.rcx,entry.rdx,entry.r8,entry.r9,argument(4)});
            case D3D11StreamDirect::Setter:
                if(!d3d11_setter_front_path(bridge,memory,argument,load,method.setter,x86_))return false;
                ++bridge.setter_front_hits;return true;
            case D3D11StreamDirect::Draw:{
                // 下一份快照還在命令執行緒手上時要等；等待不可持鎖，交給 d3d11_stream_prepare_draw。
                if(entry.rcx!=stream.draw_context_pointer)return false;
                const auto found=bridge.objects.find_fast(entry.rcx);
                if(found==bridge.objects.end() || !found->second.identity || !found->second.identity->pipeline || !found->second.identity->native)return false;
                const auto& pipeline=*found->second.identity->pipeline;if(pipeline.draw_caches.empty())return false;
                if(const auto& next=pipeline.draw_caches[(pipeline.draw_slot+1)%pipeline.draw_caches.size()];next && !found->second.identity->native->graphics_reached(next->ticket))return false;
                std::array<std::uint64_t,6> values{};for(unsigned i=0;i<std::min<unsigned>(entry.service->arguments,values.size());++i)values[i]=argument(i);
                if(!d3d11_draw_front_path(bridge,values,method.draw,entry.service->symbol,[]{}))return false;
                ++bridge.draw_front_hits;return true;
            }
            case D3D11StreamDirect::None:break;
            }
            return false;
        };
        // 信箱裡的呈現：序號 after 之前的命令都做完才執行，之後的命令等它。
        const bool foreign=stream.foreign_ready.load(std::memory_order_acquire)!=0;
        if(foreign && tail>=stream.foreign_after){
            execute(stream.foreign);
            stream.foreign_ready.store(0,std::memory_order_release);
            release_pool.drain();
            stream.busy.store(0,std::memory_order_release);
            continue;
        }
        const auto batch_end=std::min({head,tail+16,foreign?stream.foreign_after:head});
        while(tail<batch_end){
            const auto& entry=stream.entries[tail&(stream.slots-1)];
            const auto* direct=batch_locks && !entry.present && entry.snapshot_at==UINT64_MAX && static_cast<std::size_t>(entry.service-descriptors)<direct_methods.size()?&direct_methods[static_cast<std::size_t>(entry.service-descriptors)]:nullptr;
            if(direct && direct->kind!=D3D11StreamDirect::None){
                if(!outer_mapping.owns_lock()){outer_mapping.lock();lock_graphics(outer_graphics);}
                if(!execute_direct(entry,*direct))direct=nullptr;
            }else direct=nullptr;
            // 快照 Unmap 只需要圖形鎖，放在外層兩把鎖之下也符合鎖序；繪製（D 開頭）與呈現先放開外層，照原本逐筆流程執行。
            const bool plain=batch_locks && !entry.present && (entry.snapshot_at!=UINT64_MAX || entry.service->symbol.front()!='D');
            if(!direct){
                if(!plain)release_outer();
                else if(!outer_mapping.owns_lock()){outer_mapping.lock();lock_graphics(outer_graphics);}
                execute(entry);
            }
            ++tail;
            stream.arena_tail.store(entry.arena_end,std::memory_order_release);
            stream.snapshot_tail.store(entry.snapshot_end,std::memory_order_release);
            stream.tail.store(tail,std::memory_order_release);
            // 有人等圖形鎖就讓一下（重入鎖不公平，串流執行緒否則會立刻搶回；對方的呼叫都很短）。
            if(outer_mapping.owns_lock() && (graphics_waiters().load(std::memory_order_relaxed) || detail::parallel_mapping_mutex().writer_waiting() ||
               stream.paused.load(std::memory_order_relaxed)))release_outer();
            for(unsigned spins=0;spins<256 && graphics_waiters().load(std::memory_order_relaxed);++spins)d3d11_stream_pause_cpu();
        }
        release_outer();
        release_pool.drain();
        stream.busy.store(0,std::memory_order_release);
    }
}
void WindowsServices::d3d11_stream_setup(GuestMemory& memory,const std::uint64_t guest_base){
    const auto arena_base=guest_base+D3D11CommandStream::mapped_bytes;
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_STREAM");return !value || std::string_view(value)!="0";}();
    if(!enabled)return;
    if(!memory.range_available(GuestAddress{guest_base},D3D11CommandStream::mapped_bytes+D3D11CommandStream::arena_bytes)){
        // PE32 的位址落在一般使用者範圍內，可能已被映像或配置占用：不建立串流，D3D11 方法照舊在 worker 同步執行。
        if(x86_)return;
        throw std::runtime_error("D3D11 命令串流的環狀緩衝位址已被占用");
    }
    if(x86_ && (guest_base>UINT32_MAX || guest_base+D3D11CommandStream::mapped_bytes+D3D11CommandStream::arena_bytes>UINT32_MAX))return;
    static const bool x86_enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_STREAM_X86");return !value || std::string_view(value)!="0";}();
    if(x86_ && !x86_enabled)return;
    auto stream=std::make_shared<D3D11CommandStream>();
    stream->backing=std::make_shared<MemoryBacking>(D3D11CommandStream::mapped_bytes);
    memory.map_shared(GuestAddress{guest_base},D3D11CommandStream::mapped_bytes,read_write,stream->backing);
    stream->guest_base=guest_base;stream->host_base=stream->backing->data();
    stream->arena=std::make_shared<MemoryBacking>(D3D11CommandStream::arena_bytes);
    memory.map_shared(GuestAddress{arena_base},D3D11CommandStream::arena_bytes,read_write,stream->arena);
    stream->arena_base=arena_base;stream->arena_host=stream->arena->data();
    stream->snapshot=std::make_unique_for_overwrite<std::uint8_t[]>(D3D11CommandStream::snapshot_bytes);
    d3d11_stream_guest_processors().store(static_cast<unsigned>(runtime_.processor_count),std::memory_order_relaxed);
    if(!x86_ && d3d11_stream_resident_enabled() && !d3d11_resident_stream.load(std::memory_order_acquire)){
        auto& descriptor=d3d11_resident_descriptor();
        const GuestState probe{};const WindowsServiceDescriptor sample{};
        descriptor.context=&stream->context;descriptor.owner=&stream->owner;
        descriptor.gs_offset=static_cast<std::uint64_t>(reinterpret_cast<const std::uint8_t*>(&probe.gs_base)-reinterpret_cast<const std::uint8_t*>(&probe));
        descriptor.failed=&stream->failed;descriptor.paused=&stream->paused;descriptor.head=&stream->head;descriptor.cached_tail=&stream->cached_tail;
        descriptor.slots=stream->slots;descriptor.entries=stream->entries.get();descriptor.entry_size=sizeof(D3D11CommandStream::Entry);
        descriptor.host_base=stream->host_base;descriptor.guest_base=stream->guest_base;
        descriptor.arena_head=&stream->arena_head;descriptor.snapshot_head=&stream->snapshot_head;
        descriptor.descriptors=runtime_service_descriptors().data();descriptor.descriptor_size=sizeof(WindowsServiceDescriptor);
        descriptor.arguments_offset=static_cast<std::uint64_t>(reinterpret_cast<const std::uint8_t*>(&sample.arguments)-reinterpret_cast<const std::uint8_t*>(&sample));
        descriptor.stub_begin=stub_base_.value+(detail::stub_service_count()-runtime_service_descriptors().size())*16;descriptor.sleeping=&stream->sleeping;descriptor.wake=&x64arm_d3d11_stream_resident_wake;
        descriptor.enqueued=&stream->enqueued;descriptor.permissions_offset=GuestMemory::native_layout().mmu_permissions;
        descriptor.relaxed_publish=d3d11_stream_relaxed_publish()?1:0;
        static const bool constant_dedup=[] {const auto* value=std::getenv("X64ARM_D3D11_STREAM_CONSTANT_DEDUP");return !value || std::string_view(value)!="0";}();
        descriptor.classes=d3d11_stream_resident_classes().data();descriptor.constant_dedup=constant_dedup?1:0;
        descriptor.constant_epoch=&stream->constant_epoch;descriptor.constant_epoch_seen=&stream->constant_epoch_seen;
        descriptor.constant_bindings=stream->constant_bindings.data();descriptor.constant_skips=&stream->constant_skips;
        descriptor.front_entries=stream->front_maps.entries.get();descriptor.front_multiplier=D3D11FrontMapTable::multiplier;
        descriptor.front_shift=D3D11FrontMapTable::shift;descriptor.front_mask=D3D11FrontMapTable::capacity-1;
        descriptor.snapshot_cached_tail=&stream->snapshot_cached_tail;
        descriptor.front_epoch=&stream->front_epoch;descriptor.front_epoch_seen=&stream->front_epoch_seen;descriptor.tail=&stream->tail;
        descriptor.snapshot=stream->snapshot.get();descriptor.snapshot_tail=&stream->snapshot_tail;
        descriptor.snapshot_bytes=D3D11CommandStream::snapshot_bytes;descriptor.snapshot_item_limit=D3D11CommandStream::snapshot_item_limit;
        descriptor.front_maps_taken=&stream->front_maps_taken;descriptor.front_unmaps_taken=&stream->front_unmaps_taken;
        d3d11_resident_stream.store(stream.get(),std::memory_order_release);
        std::atomic_ref(descriptor.enabled).store(1,std::memory_order_seq_cst);
    }
    d3d11_stream_=std::move(stream);
}
void WindowsServices::d3d11_stream_trace() const noexcept {
    if(!d3d11_stream_)return;
    const auto& stream=*d3d11_stream_;
    std::fprintf(stderr,"[d3d11_stream] head=%llu tail=%llu sleeping=%u paused=%u context=0x%llx owner=0x%llx failed=%d enqueued=%llu locked=%llu rejected=%llu drains=%llu drain_ns=%llu full_waits=%llu full_ns=%llu pauses=%llu pause_ns=%llu paused_ns=%llu idle_ns=%llu present_ready_ns=%llu present_wait_ns=%llu front_maps=%llu front_unmaps=%llu front_used=%zu front_refused=%llu constant_skips=%llu full_enqueues=%llu resident_entries=%llu resident_direct=%llu draw_waits=%llu draw_wait_ns=%llu draw_expansions=%llu top:",
        static_cast<unsigned long long>(stream.head.load()),static_cast<unsigned long long>(stream.tail.load()),stream.sleeping.load(),stream.paused.load(),
        static_cast<unsigned long long>(stream.context.load()),static_cast<unsigned long long>(stream.owner.load()),stream.failed.load()?1:0,
        static_cast<unsigned long long>(stream.enqueued.load()),static_cast<unsigned long long>(stream.locked_enqueues.load()),static_cast<unsigned long long>(stream.rejected.load()),static_cast<unsigned long long>(stream.drain_waits.load()),
        static_cast<unsigned long long>(stream.drain_ns.load()),static_cast<unsigned long long>(stream.full_waits.load()),static_cast<unsigned long long>(stream.full_ns.load()),
        static_cast<unsigned long long>(stream.pauses.load()),static_cast<unsigned long long>(stream.pause_ns.load()),
        static_cast<unsigned long long>(stream.paused_ns.load()),static_cast<unsigned long long>(stream.idle_ns.load()),static_cast<unsigned long long>(stream.present_ready_ns.load()),static_cast<unsigned long long>(stream.present_wait_ns.load()),
        static_cast<unsigned long long>(stream.front_maps_taken.load()),static_cast<unsigned long long>(stream.front_unmaps_taken.load()),stream.front_maps.used,static_cast<unsigned long long>(stream.front_maps.refused),static_cast<unsigned long long>(stream.constant_skips.load()),static_cast<unsigned long long>(stream.full_enqueues.load()),
        static_cast<unsigned long long>(d3d11_resident_descriptor().entries_seen),static_cast<unsigned long long>(d3d11_resident_descriptor().direct_enqueues),
        static_cast<unsigned long long>(stream.draw_waits.load()),static_cast<unsigned long long>(stream.draw_wait_ns.load()),static_cast<unsigned long long>(stream.draw_expansions.load()));
    const auto descriptors=runtime_service_descriptors();std::vector<std::pair<std::uint32_t,std::size_t>> rows;
    for(std::size_t i=0;i<stream.service_count;++i)if(const auto value=stream.drains_by_service[i].load(std::memory_order_relaxed))rows.emplace_back(value,i);
    std::sort(rows.rbegin(),rows.rend());
    for(std::size_t i=0;i<std::min<std::size_t>(rows.size(),12);++i)std::fprintf(stderr," %.*s=%u",static_cast<int>(descriptors[rows[i].second].symbol.size()),descriptors[rows[i].second].symbol.data(),rows[i].first);
    std::fprintf(stderr,"\n");
    std::fprintf(stderr,"[d3d11_stream] shared=%d request=%d shared_entries=%llu contended=%llu leaves=%llu switches=%llu longest=%llu\n",stream.shared.load()?1:0,stream.share_request.load()?1:0,
        static_cast<unsigned long long>(stream.shared_entries),static_cast<unsigned long long>(stream.shared_contended.load()),
        static_cast<unsigned long long>(stream.shared_leaves.load()),static_cast<unsigned long long>(stream.shared_switches),static_cast<unsigned long long>(std::max(stream.shared_solo_most,stream.shared_solo)));
    d3d11_deferred_streams().for_each([&](const D3D11CommandStream& record){
        std::fprintf(stderr,"[d3d11_stream] record context=0x%llx owner=0x%llx head=%llu tail=%llu failed=%d enqueued=%llu locked=%llu rejected=%llu drains=%llu drain_ns=%llu full_waits=%llu full_ns=%llu pauses=%llu idle_ns=%llu constant_skips=%llu",
            static_cast<unsigned long long>(record.context.load()),static_cast<unsigned long long>(record.owner.load()),static_cast<unsigned long long>(record.head.load()),
            static_cast<unsigned long long>(record.tail.load()),record.failed.load()?1:0,static_cast<unsigned long long>(record.enqueued.load()),
            static_cast<unsigned long long>(record.locked_enqueues.load()),static_cast<unsigned long long>(record.rejected.load()),static_cast<unsigned long long>(record.drain_waits.load()),
            static_cast<unsigned long long>(record.drain_ns.load()),static_cast<unsigned long long>(record.full_waits.load()),static_cast<unsigned long long>(record.full_ns.load()),
            static_cast<unsigned long long>(record.pauses.load()),static_cast<unsigned long long>(record.idle_ns.load()),static_cast<unsigned long long>(record.constant_skips.load()));
        std::vector<std::pair<std::uint32_t,std::size_t>> record_rows;
        for(std::size_t i=0;i<record.service_count;++i)if(const auto value=record.drains_by_service[i].load(std::memory_order_relaxed))record_rows.emplace_back(value,i);
        std::sort(record_rows.rbegin(),record_rows.rend());
        for(std::size_t i=0;i<std::min<std::size_t>(record_rows.size(),12);++i)std::fprintf(stderr," %.*s=%u",static_cast<int>(descriptors[record_rows[i].second].symbol.size()),descriptors[record_rows[i].second].symbol.data(),record_rows[i].first);
        std::fprintf(stderr,"\n");
    });
}
bool WindowsServices::d3d11_stream_failed() const noexcept {
    if(!d3d11_stream_)return false;
    if(d3d11_stream_->failed.load(std::memory_order_acquire))return true;
    bool failed=false;
    if(d3d11_deferred_streams().count.load(std::memory_order_relaxed))d3d11_deferred_streams().for_each([&](const D3D11CommandStream& record){if(record.failed.load(std::memory_order_acquire))failed=true;});
    return failed;
}
namespace {bool stream_head_differs(const D3D11CommandStream& stream) noexcept {return stream.head.load(std::memory_order_acquire)!=stream.tail.load(std::memory_order_acquire) || stream.foreign_ready.load(std::memory_order_acquire);}}
void WindowsServices::d3d11_stream_rethrow(){
    if(!d3d11_stream_)return;
    if(detail::parallel_mapping_mutex().held_exclusive())return;
    // 次要環（延遲內容的錄製）失敗：其餘命令已被丟棄，等它走完後在這個完整服務邊界重新拋出。
    if(d3d11_deferred_streams().count.load(std::memory_order_relaxed)){
        std::exception_ptr pending;
        d3d11_deferred_streams().for_each([&](D3D11CommandStream& record){
            if(!record.failed.load(std::memory_order_acquire))return;
            d3d11_deferred_stream_drain(record);(void)d3d11_stream_pause(record);
            if(record.failure && !pending)pending=record.failure;
            record.failure=nullptr;record.failed.store(false,std::memory_order_release);
        });
        if(pending)std::rethrow_exception(pending);
    }
    if(!d3d11_stream_->failed.load(std::memory_order_acquire))return;
    if(stream_head_differs(*d3d11_stream_)){d3d11_stream_->paused.store(0,std::memory_order_seq_cst);d3d11_stream_->paused.notify_one();d3d11_stream_drain();d3d11_stream_quiesced();}
    auto& stream=*d3d11_stream_;
    if(stream.failure){const auto pending=std::exchange(stream.failure,nullptr);stream.failed.store(false,std::memory_order_release);std::rethrow_exception(pending);}
}
// 全部 worker 都已停止之後呼叫（協調者上、不持 provider 鎖）：等串流執行緒離開目前的命令並擋住下一筆；佇列留著，worker 恢復後繼續。
// 呼叫點：完整排程開頭（after_resident_parallel）、完整服務入口、例外派送入口；全停之後到這些點之間只有唯讀與 native MMU 重整。
void WindowsServices::d3d11_stream_quiesced() noexcept {
    if(!d3d11_stream_)return;
    auto& stream=*d3d11_stream_;
    // 呼叫者持獨占鎖時串流執行緒已被擋在共用鎖外（不碰記憶體）；在這裡等它會互等。
    if(detail::parallel_mapping_mutex().held_exclusive())return;
    if(const auto waited=d3d11_stream_pause(stream))stream.pause_ns.fetch_add(waited,std::memory_order_relaxed);
    if(d3d11_deferred_streams().count.load(std::memory_order_relaxed))d3d11_deferred_streams().for_each([](D3D11CommandStream& record){
        if(const auto waited=d3d11_stream_pause(record))record.pause_ns.fetch_add(waited,std::memory_order_relaxed);});
}
// 完整服務要碰 D3D11 狀態：放行串流執行緒直到佇列清空，再擋回去。worker 都已停止，不會有新命令。清除擁有者讓下一個呼叫者重新認領（可能換執行緒或內容）。
void WindowsServices::d3d11_stream_full_service_sync(const WindowsServiceDescriptor& service) noexcept {
    if(!d3d11_stream_)return;
    auto& stream=*d3d11_stream_;
    if(detail::parallel_mapping_mutex().held_exclusive())return;
    if(service.family=="internal-d3d11" && d3d11_stream_class(service.symbol)==D3D11StreamClass::NoDrain)return;
    // 延遲內容的次要環：完整服務可能銷毀物件或在同一個內容上同步執行，先讓排入的命令錄完（d3d11_deferred_stream_drain 會放行再擋回）。
    d3d11_deferred_streams_drain();
    if(stream.head.load(std::memory_order_acquire)!=stream.tail.load(std::memory_order_acquire) || stream.foreign_ready.load(std::memory_order_acquire)){
        stream.paused.store(0,std::memory_order_seq_cst);stream.paused.notify_one();
        d3d11_stream_drain();
        d3d11_stream_quiesced();
    }
    // 交換鏈方法會直接用呈現也在用的物件：先等命令執行緒上的呈現做完。串流執行緒已暫停，不會再投遞；present_producer 只有它會寫。
    if(stream.presents_done->load(std::memory_order_acquire)<stream.presents_posted && stream.present_producer){
        try{stream.present_producer->graphics_sync();}
        catch(...){if(!stream.failure)stream.failure=std::current_exception();stream.failed.store(true,std::memory_order_release);}
    }
    // 前端路徑對應中的資源：下一次 Unmap 可能來自別的執行緒或走完整路徑，對應狀態轉回物件上。
    if(d3d11_)stream.front_maps.for_each([&](D3D11FrontMapTable::Entry& map){
        if(!map.mapped)return;
        const auto found=d3d11_->objects.find_fast(map.key);
        if(found!=d3d11_->objects.end() && found->second.identity)found->second.identity->subresource_maps.emplace(0U,Identity::SubresourceMap{map.pointer,map.size,4U});
        map.mapped=0;
    });
    stream.context.store(0,std::memory_order_relaxed);stream.owner.store(0,std::memory_order_relaxed);
}
// 完整路徑上擁有者自己的立即內容 Map／Unmap：與協調者本地路徑（d3d11_stream_coordinated）相同，只等同一資源排在佇列裡的命令，
// 不排空整條佇列、不清除擁有者。可對應的資源（staging、dynamic）只會被 Copy／Update／Unmap 寫入，這些都記在 pending；讀回本身會等命令執行緒與 GPU。
// 全停期間擁有者的待辦服務在這裡執行（《崛起》地熱谷 4 vCPU 繪製執行緒每秒約 300 次 Map(DISCARD)、20 次 Unmap 走完整路徑，每次排空 0.25～3 ms，
// 並清除擁有者使緊接的設定也落到完整路徑）。這個資源若仍是前端對應中，先把對應狀態轉回物件，Unmap 才找得到。
// 繪製執行緒完整路徑 Map 250→22 µs、Unmap 2～3 ms→0.2 ms；地熱谷 2 vCPU 交錯各三輪 43.5／43.6／43.6 對 43.2／43.7／41.7（平均 +1.6%，較穩定）。X64ARM_D3D11_STREAM_FULL_MAP=0 關閉。
bool WindowsServices::d3d11_stream_owner_resource_sync(const GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_STREAM_FULL_MAP");return !value || std::string_view(value)!="0";}();
    // 以 RCX／RDX 判斷擁有者與資源，只適用 x64；PE32 走完整排空。
    if(!enabled || !d3d11_stream_ || x86_ || service.family!="internal-d3d11")return false;
    auto& stream=*d3d11_stream_;
    if(detail::parallel_mapping_mutex().held_exclusive())return false;
    const auto kind=d3d11_stream_class(service.symbol);
    if(kind!=D3D11StreamClass::Map && kind!=D3D11StreamClass::Unmap && kind!=D3D11StreamClass::GetData)return false;
    const auto owner=stream.owner.load(std::memory_order_relaxed),context=stream.context.load(std::memory_order_relaxed);
    // 共用生產者模式：每條在立即內容上呼叫的執行緒都是生產者；完整服務時全部 worker 已停下，沒有人在入口內，可以讀生產端的表。
    if(!context || state.reg(Gpr::Rcx)!=context || !(stream.shared.load(std::memory_order_relaxed) || (owner && state.gs_base==owner)))return false;
    const auto resource=state.reg(Gpr::Rdx);
    // 擁有者正停在這次服務，可以讀它的私有表；串流執行緒暫停中，要等待就先放行，等完再擋回去。DO_NOT_WAIT 的 Map 不等。
    if(const auto found=stream.pending.find(resource);found!=stream.pending.end() && stream.tail.load(std::memory_order_acquire)<found->second &&
       !(kind==D3D11StreamClass::Map && d3d11_map_do_not_wait(state,memory,false))){
        stream.paused.store(0,std::memory_order_seq_cst);stream.paused.notify_one();
        d3d11_stream_wait(stream,found->second);
        d3d11_stream_quiesced();
    }
    // 查詢結果只依賴這個查詢的 End（上面已等到它處理完）；GPU 還沒完成就照常回 S_FALSE，不必等佇列裡其餘的命令。
    if(kind==D3D11StreamClass::GetData)return true;
    if(d3d11_)if(auto* const map=stream.front_maps.find(resource);map && map->mapped){
        const auto found=d3d11_->objects.find_fast(resource);
        if(found!=d3d11_->objects.end() && found->second.identity)found->second.identity->subresource_maps.emplace(0U,Identity::SubresourceMap{map->pointer,map->size,4U});
        map->mapped=0;
    }
    stream.update_epoch.fetch_add(1,std::memory_order_release);
    return true;
}
// 串流擁有者在全停中交給協調者的呼叫（worker 到服務邊界時已有全停請求，就不在 worker 執行，見 aot_engine 的 worker 服務出口）：
// 能排入命令環的方法由協調者代擁有者排入，與 worker 上的 d3d11_stream_entry 同一流程，不排空整條佇列、不清除擁有者。
// 原本走 d3d11_stream_full_service_sync：《崛起》地熱谷 4 vCPU 繪製執行緒的設定方法每秒十多次落到這裡，每次排空約 2 ms，
// 擁有者被清除後緊接的設定也要重新認領。擁有者停在這次服務，生產端狀態此時只有協調者會碰；排入可能要等環或快照區有空位，
// 期間放行串流執行緒（與排空相同只在協調者等待時放行），完成後再擋回。同步類、Present 與其他方法照舊。X64ARM_D3D11_STREAM_FULL_ENQUEUE=0 關閉。
bool WindowsServices::d3d11_stream_full_enqueue(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service){
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_STREAM_FULL_ENQUEUE");return !value || std::string_view(value)!="0";}();
    if(!enabled || !d3d11_stream_ || x86_ || service.family!="internal-d3d11" || detail::parallel_mapping_mutex().held_exclusive())return false;
    auto& stream=*d3d11_stream_;
    const auto owner=stream.owner.load(std::memory_order_relaxed),context=stream.context.load(std::memory_order_relaxed);
    // 共用生產者模式：任何在立即內容上呼叫的執行緒都能排入（入口會取得生產端的鎖；全停中沒有其他生產者）。
    if(!context || state.reg(Gpr::Rcx)!=context || stream.failed.load(std::memory_order_acquire) ||
       !(stream.shared.load(std::memory_order_relaxed) || (owner && state.gs_base==owner)))return false;
    if(detail::runtime_stub_descriptor(stub_base_,state.rip)!=&service)return false;
    switch(d3d11_stream_class(service.symbol)){
    case D3D11StreamClass::Scalar:case D3D11StreamClass::Shader:case D3D11StreamClass::Constants:case D3D11StreamClass::Pointers:
    case D3D11StreamClass::VertexBuffers:case D3D11StreamClass::Viewports:case D3D11StreamClass::Scissors:case D3D11StreamClass::Blend:
    case D3D11StreamClass::Uavs:case D3D11StreamClass::Targets:case D3D11StreamClass::TargetsUavs:case D3D11StreamClass::Clear:
    case D3D11StreamClass::ClearDepth:case D3D11StreamClass::Query:case D3D11StreamClass::Update:case D3D11StreamClass::Copy:
    case D3D11StreamClass::Unmap:case D3D11StreamClass::Map:case D3D11StreamClass::Release:case D3D11StreamClass::GetData:break;
    default:return false;
    }
    const auto step=d3d11_stream_entry(state,memory);
    d3d11_stream_quiesced();
    if(step!=D3D11StreamStep::Done)return false;
    stream.full_enqueues.fetch_add(1,std::memory_order_relaxed);
    return true;
}
// 協調者本地的 D3D11 方法（持獨占映射鎖之前）：裝置建立只新增物件，不依賴佇列；只讀物件自身狀態的方法也一樣；
// 立即內容的 Map／Unmap 只要等同一資源上排隊的命令：可對應的資源（staging、dynamic）只會被 Copy／Update／Unmap 寫入，不能當輸出目標，這些都記在 pending；讀回本身會等命令執行緒與 GPU。
// 對應期間客體不能對這個資源發出命令，Unmap 的上傳因此排在佇列裡較早的命令之前也不會被看到。其他方法要看到前面命令的結果。
void WindowsServices::d3d11_stream_coordinated(const GuestState& state,GuestMemory& memory,const bool device_creation) noexcept {
    if(!d3d11_stream_ || device_creation)return;
    auto& stream=*d3d11_stream_;
    const auto* const descriptor=detail::runtime_stub_descriptor(stub_base_,state.rip);
    const auto service_index=descriptor?static_cast<std::size_t>(descriptor-runtime_service_descriptors().data()):SIZE_MAX;
    const auto kind=descriptor?d3d11_stream_classes()[service_index]:D3D11StreamClass::Sync;
    if(kind==D3D11StreamClass::NoDrain)return;
    // 延遲內容的次要環：Map／Unmap 不依賴排入的命令（見 D3D11DeferredStreams 的契約），其他方法可能在同一個內容上同步執行或銷毀物件，先等全部錄完。
    if(kind!=D3D11StreamClass::Map && kind!=D3D11StreamClass::Unmap)d3d11_deferred_streams_drain();
    // 延遲內容上的呼叫只錄進它自己的命令清單，與立即內容排在串流裡的命令無關：和 worker 路徑（d3d11_stream_entry）相同，不必等串流清空。
    // 協調者自己的客體執行緒（主迴圈放在宿主啟動的回呼裡的程式）原本每次呼叫都等渲染執行緒的整個佇列：Persona 5 Royal 主執行緒
    // 在延遲內容上的 Map 每次等 9～12 ms。X64ARM_D3D11_STREAM_COORDINATED_DEFERRED=0 關閉。
    {
        static const bool deferred_enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_STREAM_COORDINATED_DEFERRED");return !value || std::string_view(value)!="0";}();
        if(deferred_enabled && !x86_ && kind!=D3D11StreamClass::Sync && d3d11_deferred_no_drain(state.reg(Gpr::Rcx))){
            stream.update_epoch.fetch_add(1,std::memory_order_release);return;
        }
    }
    // 共用生產者模式的 Map／Unmap：與擁有者相同只等同一資源排隊的命令。生產端的表要在生產端的鎖內讀；這裡可能持映射獨占鎖，
    // 而持鎖的生產者可能正等映射共用鎖，所以只嘗試有限次，取不到就照非擁有者整條排空。
    if(!x86_ && (kind==D3D11StreamClass::Map || kind==D3D11StreamClass::Unmap) && stream.shared.load(std::memory_order_relaxed) &&
       state.reg(Gpr::Rcx) && state.reg(Gpr::Rcx)==stream.context.load(std::memory_order_relaxed)){
        bool held=false;
        for(unsigned spins=0;spins<256 && !held;++spins){
            std::uint64_t expected=0;
            // 鎖值只要不是 0、也不會等於任何 TEB 即可（常駐入口以 owner 等於自己的 TEB 為條件）。
            held=stream.owner.compare_exchange_weak(expected,1,std::memory_order_acquire,std::memory_order_relaxed);
            if(!held)d3d11_stream_pause_cpu();
        }
        if(held){
            std::uint64_t target=0;
            if(const auto found=stream.pending.find(state.reg(Gpr::Rdx));found!=stream.pending.end())target=found->second;
            stream.owner.store(0,std::memory_order_release);
            if(target && stream.tail.load(std::memory_order_acquire)<target)d3d11_stream_wait(stream,target);
            stream.update_epoch.fetch_add(1,std::memory_order_release);
            return;
        }
    }
    // 擁有者正停在這次服務等回覆，這裡可以讀它的私有表。
    if(!x86_ && (kind==D3D11StreamClass::Map || kind==D3D11StreamClass::Unmap) && state.reg(Gpr::Rcx)==stream.context.load(std::memory_order_relaxed) && state.gs_base==stream.owner.load(std::memory_order_relaxed)){
        if(const auto found=stream.pending.find(state.reg(Gpr::Rdx));found!=stream.pending.end() &&
           !(kind==D3D11StreamClass::Map && d3d11_map_do_not_wait(state,memory,false)))d3d11_stream_wait(stream,found->second);
        stream.update_epoch.fetch_add(1,std::memory_order_release);
        return;
    }
    stream.constant_epoch.fetch_add(1,std::memory_order_release);
    if(descriptor && stream.head.load(std::memory_order_relaxed)!=stream.tail.load(std::memory_order_acquire))stream.drains_by_service[service_index].fetch_add(1,std::memory_order_relaxed);
    // 診斷：協調者路徑整條排空的呼叫（X64ARM_TRACE_D3D11_COORD_DRAIN=1，前 200 筆）。
    {
        static const bool trace=std::getenv("X64ARM_TRACE_D3D11_COORD_DRAIN")!=nullptr;
        static std::atomic<unsigned> traced{};
        if(trace && descriptor && stream.head.load(std::memory_order_relaxed)-stream.tail.load(std::memory_order_acquire)>64 && traced.fetch_add(1,std::memory_order_relaxed)<400){
            const auto rcx=state.reg(Gpr::Rcx);
            std::fprintf(stderr,"[d3d11_coord_drain] %.*s rcx=%llx immediate=%d deferred=%d owner=%d gs=%llx rdx=%llx r8=%llx r9=%llx backlog=%llu\n",
                static_cast<int>(descriptor->symbol.size()),descriptor->symbol.data(),static_cast<unsigned long long>(rcx),
                stream.context.load(std::memory_order_relaxed)?rcx==stream.context.load(std::memory_order_relaxed):-1,d3d11_deferred_contexts().contains(rcx),stream.owner.load(std::memory_order_relaxed)?state.gs_base==stream.owner.load(std::memory_order_relaxed):-1,
                static_cast<unsigned long long>(state.gs_base),static_cast<unsigned long long>(state.reg(Gpr::Rdx)),static_cast<unsigned long long>(state.reg(Gpr::R8)),
                static_cast<unsigned long long>(state.reg(Gpr::R9)),static_cast<unsigned long long>(stream.head.load(std::memory_order_relaxed)-stream.tail.load(std::memory_order_acquire)));
        }
    }
    d3d11_stream_drain();
    // 非持久 Map 可能建立持久映射：可排入更新的緩衝要重新核對。
    d3d11_stream_->update_epoch.fetch_add(1,std::memory_order_release);
}
// Present 的 stub：讓 worker 先經過 d3d11_stream_entry（排入，或不合資格時先等佇列清空再交回協調者）。
bool WindowsServices::d3d11_stream_worker_stub(const GuestAddress address) const noexcept {
    const auto* const descriptor=detail::runtime_stub_descriptor(stub_base_,address);
    return descriptor && d3d11_stream_classes()[static_cast<std::size_t>(descriptor-runtime_service_descriptors().data())]==D3D11StreamClass::Present;
}
