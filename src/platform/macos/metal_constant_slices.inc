// 小型常數緩衝的共用區塊。
//
// D3D11 程式每次繪製前常以 UpdateSubresource 或 Map(WRITE_DISCARD) 整份改寫幾個數十位元組的常數緩衝。每次都換一個獨立的
// MTLBuffer 時，要查使用狀態、取回收池、重新保留額度、建立兩個暫時資源並登記到每個在途批次，成本遠高於內容本身。
// 這裡改成從一塊共用緩衝依序切片：每次整份寫入一律用新的切片，不必查詢 GPU 是否仍在使用；綁定時只換位移。
//
// 契約：
// - 切片寫好後不再改寫（Map(NO_OVERWRITE) 例外，由應用程式保證不碰使用中的範圍），GPU 只讀，因此不需要危害追蹤。
// - 切片各占 4 KiB 以上並清零尾端，著色器讀到超出緩衝的範圍仍得到 0，與獨立緩衝相同。單位比 4 KiB 多 256 位元組：
//   切片多半只有開頭數十位元組有內容，間距若是 4 KiB 整數倍，起點全部落在相同的少數快取組，每次寫入與讀取都要重新載入。
// - 批次只登記 use；use 沒有其他持有者就表示 GPU 不再讀取。此時把仍停在該區塊的內容搬回資源自己的緩衝，整塊重複使用，
//   很少更新的常數緩衝不會各自扣住一整塊記憶體。
// - 資源自己的緩衝仍保留。複製、直接位址等其他使用者先呼叫 settle_constant_slice，把目前內容依命令順序寫回。
struct MetalConstantChunk {
    static constexpr std::uint32_t unit=4096+256,units=64; // 64 個單位剛好是 17 個 16 KiB 頁
    struct Use final:GraphicsObject {id<MTLBuffer> buffer;std::shared_ptr<GpuMemoryReservation> lease;};
    std::shared_ptr<Use> use{std::make_shared<Use>()};
    id<MTLBuffer> buffer;std::uint8_t* bytes{};
    std::uint32_t used{};                       // 已切出的單位數
    std::uint64_t closed_ns{};                  // 寫滿換下的時刻
    std::array<std::uint16_t,units> filled{};   // 各單位曾寫過的位元組數，之後的位元組保證為 0
    static constexpr std::uint32_t vacant=UINT32_MAX;
    std::array<std::uint32_t,units> owners{};   // 每個切片開頭單位的使用者（MetalConstantRing::residents 的索引）；同一切片其餘單位為 vacant
    [[nodiscard]] bool busy()const noexcept {
        if(use.use_count()>1)return true;
        std::atomic_thread_fence(std::memory_order_acquire);return false;
    }
    static std::uint32_t span(std::uint32_t width)noexcept {return (width+unit-1)/unit;}
    // 清掉前一次使用留在 [width, 單位尾端) 的內容。
    void trim(std::uint32_t first,std::uint32_t width)noexcept {
        for(std::uint32_t n=first,left=width;n<first+span(width);++n){
            const auto kept=std::min(left,unit);left-=kept;
            if(filled[n]>kept)std::memset(bytes+std::size_t{n}*unit+kept,0,filled[n]-kept);
            filled[n]=static_cast<std::uint16_t>(kept);
        }
    }
};
// 曾換到切片的資源。每次寫入只更新這裡的一般欄位，不碰資源的參照計數（同一個計數也被排入命令的執行緒反覆加減）；
// 回收區塊時才以弱參照確認資源還在。位置由資源自己記住（slice_resident），重複使用。
struct MetalConstantResident {std::weak_ptr<GraphicsResource> resource;const GraphicsResource* object{};const MetalConstantChunk* chunk{};std::uint32_t offset{};};
struct MetalConstantRing {
    // 後端的唯一編號：資源據此判斷切片與 residents 的位置是否屬於這個後端（位址可能被另一個後端重用）。
    const std::uint64_t id{[] {static std::atomic<std::uint64_t> next{};return next.fetch_add(1,std::memory_order_relaxed)+1;}()};
    std::vector<MetalConstantResident> residents;std::vector<std::uint32_t> vacancies;std::size_t sweep_at{256};
    std::uint32_t settle_in(const std::shared_ptr<GraphicsResource>& resource,std::uint32_t known){
        if(known<residents.size() && residents[known].object==resource.get() && !residents[known].resource.expired())return known;
        // 沒有停在任何區塊上就釋放的資源不會經過區塊回收，表長到門檻時一併清掉。
        if(vacancies.empty() && residents.size()>=sweep_at){
            for(std::uint32_t n=0;n<residents.size();++n)if(!residents[n].chunk && residents[n].object && residents[n].resource.expired())vacate(n);
            sweep_at=std::max<std::size_t>(256,(residents.size()-vacancies.size())*2);
        }
        if(vacancies.empty()){residents.push_back({resource,resource.get(),nullptr,0});return static_cast<std::uint32_t>(residents.size()-1);}
        const auto index=vacancies.back();vacancies.pop_back();residents[index]={resource,resource.get(),nullptr,0};return index;
    }
    void vacate(std::uint32_t index){residents[index]={};vacancies.push_back(index);}
    std::shared_ptr<MetalConstantChunk> current;
    std::deque<std::shared_ptr<MetalConstantChunk>> closed;
    std::vector<std::shared_ptr<MetalConstantChunk>> spare;
    std::size_t low{};      // 本觀察期內備用區塊的最少數量：這些從未被需要
    // 每個物件各有自己的常數緩衝、每幀改寫一次時，區塊在 GPU 用完的當下多半還是這些緩衝的目前內容：立刻回收就得逐一搬回去，
    // 下一幀又馬上被改寫。還有四分之一以上的切片有效時先留著，等它們被新內容取代；留到 hold_ns 或總數到上限才照舊搬回。
    static constexpr std::size_t hold_limit=192;static constexpr std::uint64_t hold_ns=50'000'000;
    [[nodiscard]] bool worth_holding(const MetalConstantChunk& chunk,std::uint64_t now)const noexcept {
        if(chunks()>=hold_limit || now-chunk.closed_ns>=hold_ns)return false;
        std::uint32_t slices=0,live=0;
        for(std::uint32_t unit=0;unit<chunk.used;++unit){
            const auto index=chunk.owners[unit];if(index==MetalConstantChunk::vacant)continue;
            const auto& entry=residents[index];++slices;live+=entry.chunk==&chunk && entry.offset==unit*MetalConstantChunk::unit;
        }
        return live*4>slices;
    }
    std::uint64_t held{},adopted{}; // 因此延後回收的次數；排入端寫好、直接採用的切片
    std::uint64_t writes{},created{},reused{},settled{},moved_back{},kept{}; // kept：輪到回收時仍被持有而延後的次數
    std::array<std::uint64_t,6> sizes{};  // 切片內容大小分布：256、512、1024、2048、4096 位元組以下與更大
    // 每隔一段已完成的批次釋放一部分沒有用到的備用區塊。延後回收會讓區塊成批空下來，再於下一幀用完；觀察期要涵蓋數幀，
    // 否則每幀都在釋放與重建。
    unsigned groups{};
    void retire_batch_group(){
        if(++groups&3U)return;
        const auto drop=std::min((low+3)/4,spare.size());
        spare.erase(spare.begin(),spare.begin()+static_cast<std::ptrdiff_t>(drop));low=spare.size();
    }
    [[nodiscard]] std::size_t chunks()const noexcept {return closed.size()+spare.size()+(current?1U:0U);}
    [[nodiscard]] std::string statistics()const {
        return " metal_constant_slices="+std::to_string(writes)+" metal_constant_chunks="+std::to_string(chunks())+"/"+std::to_string(created)+"/"+std::to_string(reused)+
            " metal_constant_settled="+std::to_string(settled)+"/"+std::to_string(moved_back)+"/"+std::to_string(kept)+
            " metal_constant_sizes="+std::to_string(sizes[0])+"/"+std::to_string(sizes[1])+"/"+std::to_string(sizes[2])+"/"+std::to_string(sizes[3])+"/"+std::to_string(sizes[4])+"/"+std::to_string(sizes[5])+
            " metal_constant_held="+std::to_string(held)+" metal_constant_adopted="+std::to_string(adopted);
    }
};
// 整份改寫由排入端直接寫進借來的區塊（MetalConstantLoans），編碼執行緒只換位移：內容不必先放進佇列、再由另一個核心搬一次。
// 順序與擁有權：
// - 編碼執行緒備妥區塊，依序借出；排入端只用最前面一塊，寫滿才換下一塊，都在佇列鎖內進行。
// - 編碼執行緒看到切片屬於較後面的區塊，就知道前面的區塊已寫滿，收進 closed 走一般回收。收進去之前，used 與 filled 只由排入端存取，
//   owners 在切片被採用時才由編碼執行緒填寫。
// - 沒有借到區塊、資源不符合條件或需要追蹤時走一般寫入，結果相同。
// X64ARM_METAL_CALLER_SLICES=<最小位元組數>，0 關閉（同引擎對照用）。
struct MetalConstantLoans {
    static constexpr std::size_t target=6;
    std::deque<std::shared_ptr<MetalConstantChunk>> ready;std::shared_ptr<MetalConstantChunk> filling; // 佇列鎖保護
    bool wanted{};                                            // 佇列鎖保護：排入端曾經沒有區塊可用
    std::deque<std::shared_ptr<MetalConstantChunk>> lent;     // 只由編碼執行緒存取，依借出順序
    static std::size_t smallest(){static const std::size_t value=[]()->std::size_t{const auto* text=std::getenv("X64ARM_METAL_CALLER_SLICES");
        const auto bytes=text && *text?std::strtoull(text,nullptr,10):257ULL;return bytes?static_cast<std::size_t>(bytes):SIZE_MAX;}();return value;}
    // 佇列裡至少累積這麼多件工作才由排入端代寫。X64ARM_METAL_CALLER_BACKLOG=<件數> 供對照。
    static std::size_t backlog(){static const std::size_t value=[]()->std::size_t{const auto* text=std::getenv("X64ARM_METAL_CALLER_BACKLOG");return text && *text?std::strtoull(text,nullptr,10):64ULL;}();return value;}
    // 排入端持佇列鎖：切出一片並寫入，回傳區塊與位移；放不下也沒有備用區塊時回傳空。
    std::pair<MetalConstantChunk*,std::uint32_t> write(std::span<const std::uint8_t> data)noexcept {
        const auto width=static_cast<std::uint32_t>(data.size()),count=MetalConstantChunk::span(width);
        if(!filling || filling->used+count>MetalConstantChunk::units){
            if(ready.empty()){wanted=true;return {};}
            filling=std::move(ready.front());ready.pop_front();
        }
        const auto first=filling->used,at=first*MetalConstantChunk::unit;
        std::memcpy(filling->bytes+at,data.data(),width);filling->trim(first,width);filling->used=first+count;
        return {filling.get(),at};
    }
};
// X64ARM_METAL_CONSTANT_SLICES=0 恢復每次更換獨立緩衝（同引擎對照用）。
// 位元 0：延後回收（X64ARM_METAL_CONSTANT_HOLD=0 關閉）；位元 1：排入端直接寫入切片。執行中只有 X64ARM_METAL_LIVE_TUNE 的第三個數字會改。
std::atomic<unsigned>& metal_constant_modes(){static std::atomic<unsigned> value{[] {const auto* text=std::getenv("X64ARM_METAL_CONSTANT_HOLD");return !text || std::string_view(text)!="0"?3U:2U;}()};return value;}
bool metal_constant_hold_enabled(){return metal_constant_modes().load(std::memory_order_relaxed)&1U;}
bool metal_constant_slices_enabled(){static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_CONSTANT_SLICES");return !text || std::string_view(text)!="0";}();return value;}
