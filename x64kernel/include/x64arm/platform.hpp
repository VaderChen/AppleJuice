#pragma once
#include <utility>
#include <variant>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <span>
#include <vector>
#include <atomic>
#include <memory>
#include <map>
#include <set>
#include <unordered_map>
#include <algorithm>
#include "x64arm/jit_recovery.hpp"
// 原由已移除的 llvm_region.hpp 間接提供；保留給既有消費端。
#include "x64arm/ir.hpp"
#include "x64arm/native_chain.hpp"
#include <charconv>
#include <cstdlib>
#include <string_view>
#include "x64arm/host_features.hpp"
#include "x64arm/metadata_pool.hpp"
#include "x64arm/zeroed_array.hpp"

namespace x64arm {
struct GuestState;
class GuestMemory;
void* jit_checked_memory(GuestMemory* memory, std::uint64_t address, unsigned size, unsigned permissions) noexcept;
void* jit_checked_memory_page(GuestMemory* memory, std::uint64_t address, unsigned size, unsigned permissions) noexcept;
unsigned host_physical_processors();
std::uint64_t host_physical_memory();
class Arm64CodeDescription;
class AotModule;
namespace resident_abi {struct DispatchEntry;}
struct NativeChainNode;
struct Arm64LinkSite;
class PlatformUnavailable : public std::runtime_error { using std::runtime_error::runtime_error; };
enum class ProbeStatus { Ok, Unavailable, Failed };
struct JitProbe { ProbeStatus status; std::uint32_t value{}; std::string message; };
class JitMemory {
public:
    // 每個模組自己的呼叫點快取；與其他側表同在中繼資料池。
    using SiteEntries=MetadataVector<resident_abi::DispatchEntry>;
    static constexpr std::size_t capacity_limit=std::size_t{1024}*1024*1024;
    // 只能由私有 factory 建立，完整定義與不可變內容留在平台發布器。
    class PreparedBlock;
    explicit JitMemory(std::size_t capacity);
    ~JitMemory();
    JitMemory(const JitMemory&) = delete;
    JitMemory& operator=(const JitMemory&) = delete;
    JitMemory(JitMemory&&) = delete;
    JitMemory& operator=(JitMemory&&) = delete;
    void write_return_constant(std::uint32_t value);
    std::uint32_t invoke() const;
    std::size_t capacity() const noexcept { return capacity_; }
private:
    friend class AotEngine;
    friend class NativeMemoryScope;
    friend struct JitMemoryTestAccess;
    static std::shared_ptr<const PreparedBlock> prepare_aot_module(const std::shared_ptr<const AotModule>&);
    void (*aot_module_entry(std::size_t offset,std::uint32_t word_offset) const)();
    void (*aot_module_entry(std::size_t offset,GuestAddress rip) const)();
    // share_recovery：呼叫端不保留 canonical 恢復表（例如未啟用 SMAP）時，直接把同一份表交給發布重定位，省去兩次複製；
    // 呼叫端之後持有的即為已重定位的表，restore／execution_limit 只依 id 與完成數，不受字位置影響。
    static std::shared_ptr<const PreparedBlock> prepare_unscoped_block(std::vector<std::uint32_t>& words,bool chained,std::shared_ptr<Arm64Recovery>& recovery,const std::shared_ptr<const Arm64CodeDescription>& description={},bool share_recovery=false);
    static std::shared_ptr<const PreparedBlock> finish_prepared(std::shared_ptr<const Arm64CodeDescription> description,bool chained,std::shared_ptr<Arm64Recovery> recovery,bool fold=true);
    static std::shared_ptr<const PreparedBlock> prepare_block(std::span<const std::uint32_t> words,bool chained,std::shared_ptr<const Arm64Recovery> recovery,const std::shared_ptr<const Arm64CodeDescription>& description={});
    std::size_t publish_prepared(const std::shared_ptr<const PreparedBlock>& block,
                                std::span<const resident_abi::DispatchEntry> direct_targets={},
                                std::shared_ptr<const AotModule>* linked_module=nullptr);
    // 包含作用域轉換及 IBTC 的最終碼量；容量決策不得使用 canonical words 的大小。
    static std::size_t prepared_bytes(const PreparedBlock& block) noexcept;
    std::vector<std::size_t> publish_prepared_batch(std::span<const std::shared_ptr<const PreparedBlock>> blocks);
    std::size_t publish_block(std::span<const std::uint32_t> words,bool chained=false,std::shared_ptr<const Arm64Recovery> recovery={});
    std::optional<JitRecoveryLocation> recovery_at(std::uintptr_t pc) const noexcept;
    bool guard_hardware_reads(std::uintptr_t fault_pc);
    using ChainBody = void (*)();
    ChainBody chain_entry(std::size_t offset) const;
    using BlockFunction = std::uint64_t (*)(GuestState*, GuestMemory*);
    BlockFunction block_entry(std::size_t offset) const;
    void invoke_block(std::size_t offset, GuestState& state) const;
    void clear_blocks();
    // 安全點呼叫；任何目標被撤銷／替換前，清空此 arena 的所有呼叫點快取。
    void invalidate_aot_site_caches() noexcept;
    std::span<const resident_abi::DispatchEntry> aot_site_cache_entries(std::size_t offset) const;
    void discard_block(std::size_t offset);
    // 批次回收專用：true 要求同一安全點已清除全部站點快取，且中間沒有執行客體。
    // 保留單塊入口原有契約；避免每塊回收都重掃所有仍存活的呼叫點。
    void discard_block(std::size_t offset,bool site_caches_invalidated);
    // 直接連結：把已發布串接區塊中條件出口樁的一字改為 B thunk；thunk 為固定模板，
    // 執行期核對框架、預算、目標 body 與作用域後直接進入目標節點，否則退回原出口路徑。
    // elide=true 從樁開頭連結，略過 RIP／旗標物化（呼叫端須證明目標入口不讀舊旗標）。
    // 修補與撤銷只能在沒有任何執行緒執行原生碼的安全點進行。
    struct ExitLink {std::size_t thunk{},site{};std::uint32_t original{},linked{};};
    std::vector<Arm64LinkSite> link_sites(std::size_t offset) const;
    // check_rip 非 0 時 thunk 先比對已物化的客體 RIP（動態出口的單態快取；elide 不可與之併用）。
    std::optional<ExitLink> link_exit(std::size_t offset,std::size_t index,const NativeChainNode* target,std::uint32_t source_flags,bool elide,std::uint64_t check_rip=0);
    // 還原連結點並釋放 thunk；來源區塊已撤銷時只釋放 thunk。
    void unlink_exit(const ExitLink&);
    std::size_t remaining() const noexcept { return std::max(capacity_-used_,free_sizes_.empty()?0:free_sizes_.rbegin()->first); }
    std::size_t live_bytes() const noexcept { return live_bytes_; }
    void add_free(std::size_t offset,std::size_t bytes);
    void erase_free(MetadataMap<std::size_t,std::size_t>::iterator);
    [[maybe_unused]] void* address_{};
    std::size_t capacity_{};
    [[maybe_unused]] bool ready_{};
    std::size_t used_{};
    std::size_t live_bytes_{};
    MetadataMap<std::size_t,std::size_t> free_ranges_;
    // 大小與位址共同作鍵；同尺寸空洞很多時，合併／移除仍為 O(log n)。
    MetadataSet<std::pair<std::size_t,std::size_t>> free_sizes_;
    // 發布序號跨 arena 回收保持遞增，供取樣排除同位址已換成另一段程式碼的情況。
    std::uint64_t publication_serial_{};
    // 發布後的側表只讀，同一模組的所有陣列共用一塊配置。橋接指標仍指向原有的不可變描述。
    // 批次發布與未精簡路徑沿用完整模組，保留其對外所有權與診斷資料。
    // 傾印需要完整模組；必須在第一次發布前設定，之後的發布才會保留。
    static inline std::atomic<bool> retain_modules_{};
    struct PublishedModule {
        struct Slice {
            std::uint32_t offset{},count{};
            template<class T>
            std::span<const T> read(const std::byte* base) const noexcept {
                if(!count)return {};
                return {reinterpret_cast<const T*>(base+offset),count};
            }
        };
        // 完整產物與精簡側表互斥。只有前者需要保留原生區塊的恢復表與硬體讀取回退。
        struct Ordinary {
            std::shared_ptr<const AotModule> full;
            std::shared_ptr<const Arm64Recovery> table;
            std::shared_ptr<const PreparedBlock> read_fallback;
        };
        struct Packed {
            std::shared_ptr<const std::vector<Instruction>> bridges;
            std::unique_ptr<const std::byte[],MetadataDelete> data;
            // 兩份短表共用的客體起點。執行期只需核對入口與恢復故障；
            // 片段、來源指令數與常值位置僅供傾印，傾印改用完整模組。
            std::uint64_t origin{};
            Slice entry_table,fault_table;
            void pack(const AotModule&);
        };
        std::variant<Ordinary,Packed> storage{Ordinary{}};
        const Ordinary* ordinary() const noexcept {return std::get_if<Ordinary>(&storage);}
        const Packed* packed() const noexcept {return std::get_if<Packed>(&storage);}
        const AotModule* full() const noexcept {
            const auto* block=ordinary();
            return block?block->full.get():nullptr;
        }
        explicit operator bool() const noexcept {return packed() || full();}
        // 型別與定義只存在核心私有的 aot_module.hpp，公開 SDK 無須包含編譯器。
        auto entries() const noexcept;
        auto faults() const noexcept;
    };
    struct PublishedRecovery {
        std::size_t bytes;
        bool chained;
        std::uint8_t body_words;
        std::uint64_t serial;
        PublishedModule aot_module{};
        std::shared_ptr<SiteEntries> aot_sites{};
        const Arm64Recovery* link_table() const noexcept {
            const auto* block=aot_module.ordinary();
            return chained && block && !block->full && !block->read_fallback?block->table.get():nullptr;
        }
    };
    MetadataMap<std::size_t,PublishedRecovery> recovery_;
    // 每頁獨立發布不可變排序表；訊號處理器只讀固定目錄與該頁快照，不碰 std::map。
    // 新模組只更新涵蓋的頁，不因逐次發布而複製整個 arena 的恢復資料。
    // 舊頁到一致邊界才釋放，保護仍在執行的故障處理器。
    // 第零格保存筆數，其後只引用 map 節點的不可變鍵與紀錄，省去逐筆複製位移。
    // 插入不使既有節點失效，移除仍限於安全點。訊號處理器不走訪樹或讀取連結。
    using RecoveryRecord=decltype(recovery_)::value_type;
    union RecoverySlot {std::size_t count;const RecoveryRecord* record;};
    using RecoverySnapshot=std::unique_ptr<const RecoverySlot[],MetadataDelete>;
    static constexpr std::size_t recovery_page_bytes=4096;
    std::size_t recovery_page_count_{};
    ZeroedArray<std::atomic<const RecoverySlot*>> recovery_pages_;
    std::vector<RecoverySnapshot> retired_recovery_;
    void update_recovery_snapshot(std::size_t offset,std::size_t bytes);
    void clear_recovery_snapshot() noexcept;
public:
    void reclaim_retired_recovery() noexcept;
    std::size_t retired_recovery_count() const noexcept;
private:
    // 帶模組 AOT 站點快取的已發布區塊；撤銷任一區塊時只需清這些快取，不必走訪全部 recovery_。
    // JIT 基本區塊沒有站點快取，集合為空時撤銷成本與區塊總數無關。
    // 連續陣列直接持有快取，清空時不必逐一到 recovery_ 紅黑樹查找（約六萬個模組時每次約 2 ms，
    // JIT 客體每秒數百次失效）；位移索引供 O(1) 移除。持有 shared_ptr，漏移除也只會多清一份孤立快取。
    struct AotSiteCache {std::size_t offset;std::shared_ptr<SiteEntries> entries;};
    std::vector<AotSiteCache> aot_site_caches_;
    MetadataHashMap<std::size_t,std::size_t> aot_site_positions_;
    void remember_aot_sites(std::size_t offset,const std::shared_ptr<SiteEntries>& entries);
    void forget_aot_sites(std::size_t offset) noexcept;
    static constexpr std::size_t aot_runtime_pool_max_bytes=4096;
    // 池不隸屬任何客體模組；同 arena 撤銷全部程式碼時才回收，單一模組失效不破壞其他呼叫。
    std::vector<std::size_t> aot_runtime_pools_;
    std::uint64_t aot_runtime_pools_created_{},aot_runtime_linked_modules_{},aot_runtime_calls_{};
    std::uint64_t aot_runtime_saved_words_{},aot_runtime_pool_bytes_{},aot_runtime_padding_words_{},aot_runtime_alignment_bytes_{},aot_published_words_{};
    std::uint64_t aot_direct_edges_{},aot_direct_far_edges_{};
public:
    // 固定出口已查到本體的槽位：把出口第一個字由 NOP 改成直接 B（同 arena、±128 MiB 內）；其餘繼續經槽位。回傳改寫數。
    // 其他核心可同時執行出口：NOP 與 B 互換不需要全體靜止，看到舊字只是多走一次槽位。
    std::size_t link_exits(std::span<resident_abi::DispatchEntry* const> slots);
    // 清空指向撤銷本體的槽位後，把對應出口改回 NOP；必須在釋放目標模組之前呼叫。
    void unlink_exits(std::span<const std::uintptr_t> exits);
    std::size_t exit_source_offset(std::size_t exit) const noexcept;
private:
    void write_exits(std::span<const std::pair<std::size_t,std::uint32_t>> sites);
};
std::size_t host_page_size();
JitProbe probe_jit();
std::string doctor_report();
}
