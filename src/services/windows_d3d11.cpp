#include "cold_fields.hpp"
#include "ansi_codepage.hpp"
#include "autorelease_scope.hpp"
#include "service_callback_task.hpp"
#include "d3d_format_support.hpp"
#include "dxgi_frame_statistics.hpp"
#include "x64arm/windows_paths.hpp"
#include "x64arm/zeroed_array.hpp"
#include "d3d11on12_bridge.hpp"
#include "d3d_shared_resource.hpp"
#include "guest_float_result.hpp"
#include "parallel_mapping_lock.hpp"
#include "guest_reference_count.hpp"
#include "x64arm/entry_runtime_profile.hpp"
#include <pthread.h>
#include <pthread/qos.h>
#include <time.h>
#include <thread>
#include "x64arm/entry_runtime_profile.hpp"
#include <cstdio>
#include "x64arm/resource_usage.hpp"
#include <cstdlib>
#include "windows_display_identity.hpp"
#include "vidpn_ownership.hpp"
#include "window_presentation_fault.hpp"
#include "graphics_frame_test_control.hpp"
#include "graphics_initial_upload.hpp"
#include "graphics_view_flags.hpp"
#include "x64arm/windows_services.hpp"
#include "x64arm/display_gamma.hpp"
#include <atomic>
#include <deque>
#include <mutex>
#include "x64arm/d3dx_font_raster.hpp"
#include "x64arm/d3dx_sprite_sort.hpp"
#include "x64arm/media_surface.hpp"
#include "x64arm/video_codec.hpp"
#include "x64arm/gpu_memory.hpp"
#include "x64arm/dxva_h264.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_opengl.hpp"
#include "x64arm/windows_geometry.hpp"
#include <cmath>
#include <tuple>
#include <bit>
#include <cstring>
#include <chrono>
#include <set>
#include <shared_mutex>
#include <unordered_map>
#include "d3d11_guids.hpp"
#include "d3d11_video_processor.hpp"
#include "d3d10_guids.hpp"
#include "d3dx10_version.h"
#include "d3d10_effect.hpp"
#include "d3d10_effect_disassembly.hpp"
#include "d3d10_sprite.hpp"
#include "d3d10_mesh.hpp"
#include "d3dx_sh_project.hpp"
#include "x64arm/raster_surface.hpp"
#include "x64arm/windows_fonts.hpp"
#include "x64arm/native_font_data.hpp"
#include "texture_image.hpp"
#include "texture_load.hpp"
#include "d3dx_texture_entry.hpp"
#include "d3dx_shader_entry.hpp"
#include "heap_state_writer.hpp"
#include "texture_transform.hpp"
#include "hlsl_include.hpp"
#include "hlsl_library.hpp"
#include "dxbc_reflection.hpp"
#include "d3d_stream_output.hpp"
#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <sstream>

namespace x64arm {
namespace {
using namespace d3d11_guid;
// 舊版編譯器以 DLL 版號決定可取得的反射介面；既有 43／47 呼叫者沿用原有相容範圍。
constexpr bool supports_shader_reflection(std::uint64_t abi,const Guid& iid){
    if(abi<40)return iid==d3d10_guid::IID_ID3D10ShaderReflection ||
        (abi>=33 && iid==d3d10_guid::IID_ID3D10ShaderReflection1);
    if(abi<=42)return iid==IID_ID3D11ShaderReflection;
    if(abi==46)return iid==IID_ID3D11ShaderReflection47;
    return iid==IID_ID3D11ShaderReflection || iid==IID_ID3D11ShaderReflection47 ||
        iid==IID_ID3D11ShaderReflection43 || iid==IID_ID3D12ShaderReflection;
}
constexpr std::uint32_t invalid=0x80070057U, no_interface=0x80004002U, not_supported=0x887a0004U,
    not_found=0x887a0002U, out_of_memory=0x8007000eU, failure=0x80004005U;
// 執行階段驗證不通過的呼叫。沒有回傳值的方法由執行階段略過，不影響後續呼叫；其餘方法回 E_INVALIDARG。
// 著色器轉譯與 Metal 端的 std::invalid_argument 不屬於這一類，仍視為引擎錯誤。X64ARM_D3D11_STRICT_VOID=1 時一律中止（診斷用）。
struct D3D11CallRejected final:std::invalid_argument {using std::invalid_argument::invalid_argument;};
bool d3d11_strict_void() noexcept {static const bool value=[] {const auto* text=std::getenv("X64ARM_D3D11_STRICT_VOID");return text && std::string_view(text)=="1";}();return value;}
// 每個方法在一個程序中只列出第一次，避免逐幀輸出。
void d3d11_note_rejected(std::string_view symbol,const char* detail){
    static std::mutex mutex;static std::set<std::string,std::less<>> seen;const std::lock_guard lock(mutex);
    if(seen.emplace(symbol).second)std::fprintf(stderr,"[d3d11] 略過參數或狀態不合法的呼叫 %.*s：%s\n",static_cast<int>(symbol.size()),symbol.data(),detail);
}
enum class Kind { Mesh10, MeshBuffer10, Sprite10, Font10, Effect10, EffectPool10, EffectType10, EffectVariable10, EffectScalar10, EffectVector10, EffectMatrix10, EffectString10, EffectResource10, EffectRenderTarget10, EffectDepthView10, EffectBuffer10, EffectShader10, EffectBlend10, EffectDepth10, EffectRaster10, EffectSampler10, EffectTechnique10, EffectPass10, StateBlock10, ClassLinkage, ClassInstance, Reflection, Reflection10_1, ReflectionBuffer, ReflectionVariable, ReflectionType, Device, Context, VideoDevice, VideoContext, Multithread, Texture, Decoder, View, Factory, Adapter, BufferObject, Texture1D, Texture3D, ShaderResource, Unordered, RenderTarget, DepthView, VertexShader, PixelShader, ComputeShader, GeometryShader, HullShader, DomainShader, Layout, Blend, DepthState, Raster, Sampler, Query, Predicate, CommandList, ContextState, DxgiDevice, SwapChain, Output, Blob, DxgiResource, Fence, Annotation, DataLoader, DataProcessor, On12Device, DxgiSurface, VideoEnumerator, VideoProcessor };
struct Buffer { std::uint64_t address{}; std::uint32_t capacity{}; bool acquired{}; std::vector<std::uint8_t> submitted; };
struct ReferenceSurface {
    std::array<std::int32_t,2> poc;
    std::uint64_t texture{}, generation{};
    std::uint16_t frame_num{};
};
struct RecordedGraphicsCommand {
    std::function<void(NativeOpenGlContext&)> execute;
    std::uint32_t draws{},dispatches{};
};
// invoke_d3d11 內以值捕獲 GraphicsDraw（約 62 KB）／GraphicsStage（約 10 KB）的錄製命令：若在巨型分派函式內建立 lambda 暫存，
// 每次 D3D11 呼叫（含最常見的簡單方法）的堆疊框架都包含這些空間並要逐頁探測。改在不內聯的小函式以堆積快照建立，
// 快照時點與內容不變（呼叫當下的繪製狀態）。
[[gnu::noinline]] RecordedGraphicsCommand recorded_draw(const GraphicsDraw& draw){
    auto copy=std::make_shared<const GraphicsDraw>(draw);
    // 快照之後不再改變：重播時交給後端直接排隊，不再複製（同一命令清單可重複執行，共用同一份唯讀快照）。
    return {[copy](NativeOpenGlContext& native){native.graphics_draw_shared(copy);},1,0};
}
[[gnu::noinline]] RecordedGraphicsCommand recorded_draw_auto(const GraphicsDraw& draw){
    auto copy=std::make_shared<const GraphicsDraw>(draw);
    // SO 計數由命令執行緒更新；提交當下讀取會早於前面的 SO 繪製。
    // 每次重播另建快照，保留同一 command list 重複執行的狀態獨立性。
    return {[copy](NativeOpenGlContext& native){native.graphics_post([copy](NativeGraphics& ordered){
        auto current=std::make_shared<GraphicsDraw>(*copy);
        current->count=static_cast<std::uint32_t>(current->vertices[0].resource->stream_vertices);
        ordered.graphics_draw(*current);
    });},1,0};
}
// 運算階段直接共用同一份狀態（見 GraphicsStages）：錄製端之後要改動時會先分出新的一份，快照不變。
std::shared_ptr<const GraphicsStage> recorded_compute_stage(const GraphicsStages& stages){
    std::shared_ptr<const GraphicsStage> stage=stages.part(5);return stage?stage:std::make_shared<const GraphicsStage>();
}
[[gnu::noinline]] RecordedGraphicsCommand recorded_dispatch(const GraphicsStages& stages,std::array<std::uint32_t,3> groups){
    return {[stage=recorded_compute_stage(stages),groups](NativeOpenGlContext& native){native.graphics_dispatch_shared(stage,groups);},0,1};
}
[[gnu::noinline]] RecordedGraphicsCommand recorded_dispatch_indirect(const GraphicsStages& stages,std::shared_ptr<GraphicsResource> resource,std::uint32_t offset){
    return {[stage=recorded_compute_stage(stages),resource=std::move(resource),offset](NativeOpenGlContext& native){native.graphics_dispatch_indirect_shared(stage,resource,offset);},0,1};
}
// 繪製狀態快取輪替份數：重用某份前要等命令執行緒處理完上一次用它的繪製；份數越多越能吸收突發，但增量更新要與更舊的
// 狀態比對。X64ARM_D3D11_DRAW_CACHES=<1～32>，預設 32：份數太少時，大量繪製突發會讓前端很快就追上命令執行緒，
// 只能等待。快取用到才配置。
unsigned d3d11_draw_cache_count() noexcept {
    static const unsigned value=[] {const auto* text=std::getenv("X64ARM_D3D11_DRAW_CACHES");
        const auto parsed=text && *text?std::strtoul(text,nullptr,10):32UL;return static_cast<unsigned>(std::clamp<unsigned long>(parsed,1,32));}();
    return value;
}
// 命令執行緒停在管線編譯時的份數上限：多排入的繪製讓編譯期間能一併準備它們的管線，下一次呈現後收回到平時份數。
// X64ARM_D3D11_DRAW_CACHE_STALL=<份數>（最多 1024），設成平時份數以下即不擴充。
unsigned d3d11_draw_cache_limit() noexcept {
    static const unsigned value=[] {const auto* text=std::getenv("X64ARM_D3D11_DRAW_CACHE_STALL");
        const auto parsed=text && *text?std::strtoul(text,nullptr,10):256UL;return static_cast<unsigned>(std::min<unsigned long>(parsed,1024));}();
    return value;
}
// 命令執行緒還沒跟上（多半是剛被喚醒、尚未排到核心）時，先多配置幾份繼續排入的份數上限。原本在這裡睡著等最舊的一份：
// 宿主忙碌時雙方的喚醒延遲都超過 32 份能吸收的時間，兩條執行緒便輪流睡著，每次繪製的成本多出數倍。
// 每份約 70 KB，只在需要時增加，下一次呈現後收回到平時份數。X64ARM_D3D11_DRAW_CACHE_BURST=<份數>，0 回到一律等待。
unsigned d3d11_draw_cache_burst() noexcept {
    static const unsigned value=[] {const auto* text=std::getenv("X64ARM_D3D11_DRAW_CACHE_BURST");
        const auto parsed=text && *text?std::strtoul(text,nullptr,10):96UL;return static_cast<unsigned>(std::min<unsigned long>(parsed,1024));}();
    return value;
}
// 立即內容的遮蔽查詢共用可見度池：Metal 每個 render pass 只能掛一個可見度緩衝，每個查詢各自持有緩衝時，查詢 draw
// 前後都要換 encoder（DQ3 遊戲內每幀約 128 次、占 encoder 的四分之三）。X64ARM_D3D11_VISIBILITY_POOL=0 回到每查詢緩衝。
bool d3d11_visibility_pool_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_VISIBILITY_POOL");return !value || std::string_view(value)!="0";}();
    return enabled;
}
constexpr std::uint32_t d3d11_visibility_pool_bytes=65536; // 與原每查詢緩衝相同（8192 槽），在 Metal 可見度偏移範圍內。
// D3D11 DISCARD 免複製更名（2026-12-04）：64 KiB 以上的 DYNAMIC 緩衝（常數緩衝除外）在立即內容上 Map(WRITE_DISCARD) 時，
// 交給應用程式的不是客體 heap 區塊，而是一塊同時映入客體並作為後端緩衝內容的宿主分頁（配對）；Unmap 只請後端把這個別名
// 緩衝換成資源目前的內容（graphics_adopt_alias），不複製。配對由租約持有：資源目前的內容、以及後端仍被在飛命令使用的舊內容
// 各持一份，全部放掉後配對才回到池中再交給應用程式，與驅動的緩衝更名相同。
// Persona 5 Royal 場景每幀約 182 次這種整份上傳，佔渲染執行緒服務的大半並拖住映射鎖；不上傳的上限實驗 27→50～59 FPS。
// 配對只由協調者建立（變更客體映射），依配置粒度取整後的大小與建立它的後端分類；總量上限 X64ARM_D3D11_DISCARD_ALIAS_LIMIT_MIB
// （預設 x64 512、x86 64 MiB），用完時退回原本的複製路徑。X64ARM_D3D11_DISCARD_ALIAS=0 關閉。
// 後端以 weak_ptr 識別：裝置銷毀後同一位址建立的新後端不會拿到舊後端的配對；舊後端的閒置配對在總量不足時由協調者解除映射回收。
// 延遲內容的 Map(WRITE_DISCARD) 同樣直接取配對：錄製的命令只持有租約，重播時請後端換手，不再把整份內容讀出、存進命令、再寫進後端
// （Persona 5 Royal 的大緩衝都由延遲內容寫入）。
struct D3D11DiscardAliasPool {
    using Backend=std::shared_ptr<NativeOpenGlContext>;
    struct Pair {std::uint64_t address{};std::size_t size{};std::shared_ptr<GraphicsResource> alias;std::weak_ptr<NativeOpenGlContext> native;const void* backend{};std::uint8_t* host{};};
    mutable std::mutex mutex;
    std::unordered_map<std::size_t,std::vector<Pair>> free;
    std::vector<std::weak_ptr<NativeOpenGlContext>> backends; // 曾建立配對的後端（通常一兩個）：用來發現已銷毀後端留下的配對。
    std::size_t bytes{};
    std::atomic<std::uint64_t> renames{},created{},fallbacks{};
    // 建立配對曾因總量上限或映射失敗而中止：worker 不再為了建立配對交回協調者。
    // 發現已銷毀後端的配對時清除，讓下一次交回協調者回收後重建。
    mutable std::atomic<bool> full{};
    static std::size_t rounded(std::size_t width) noexcept {return (width+0xffffU)&~std::size_t{0xffff};}
    // 同一控制區塊（排除位址重用）且同一物件（排除共用控制區塊的別名指標）。
    static bool same(const std::weak_ptr<NativeOpenGlContext>& owner,const Backend& native) noexcept {return !owner.owner_before(native) && !native.owner_before(owner);}
    static bool same(const Pair& pair,const Backend& native) noexcept {return pair.backend==native.get() && same(pair.native,native);}
    bool available(std::size_t width,const Backend& native) const {
        const std::lock_guard lock(mutex);const auto found=free.find(rounded(width));
        if(found!=free.end() && std::any_of(found->second.begin(),found->second.end(),[&](const Pair& pair){return same(pair,native);}))return true;
        if(full.load(std::memory_order_relaxed) && std::any_of(backends.begin(),backends.end(),[](const auto& owner){return owner.expired();}))
            full.store(false,std::memory_order_relaxed);
        return false;
    }
    bool take(std::size_t width,const Backend& native,Pair& out){
        const std::lock_guard lock(mutex);const auto found=free.find(rounded(width));if(found==free.end())return false;
        for(auto pair=found->second.rbegin();pair!=found->second.rend();++pair)if(same(*pair,native)){out=std::move(*pair);found->second.erase(std::next(pair).base());return true;}
        return false;
    }
    void put(Pair&& pair){
        const bool stale=pair.native.expired();const std::lock_guard lock(mutex);free[pair.size].push_back(std::move(pair));
        if(stale)full.store(false,std::memory_order_relaxed);
    }
    void track(const Backend& native){
        const std::lock_guard lock(mutex);
        if(std::none_of(backends.begin(),backends.end(),[&](const auto& owner){return same(owner,native);}))backends.emplace_back(native);
    }
    // 取出已銷毀後端的閒置配對並扣掉總量；呼叫端（協調者）解除客體映射後放掉別名緩衝。仍被租約持有的配對歸還時再回收。
    std::vector<Pair> expired(){
        std::vector<Pair> out;const std::lock_guard lock(mutex);
        for(auto& [size,list]:free){
            for(auto pair=list.begin();pair!=list.end();){
                if(!pair->native.expired()){++pair;continue;}
                bytes-=pair->size;out.push_back(std::move(*pair));pair=list.erase(pair);
            }
        }
        std::erase_if(backends,[](const auto& owner){return owner.expired();});
        return out;
    }
};
// 配對的租約：最後一個持有者（資源身分或後端的舊內容）放掉時配對回到池中；可能在後端的命令執行緒上解構。
struct D3D11DiscardAliasLease {
    D3D11DiscardAliasPool::Pair pair;std::weak_ptr<D3D11DiscardAliasPool> pool;
    D3D11DiscardAliasLease(D3D11DiscardAliasPool::Pair value,std::weak_ptr<D3D11DiscardAliasPool> owner):pair(std::move(value)),pool(std::move(owner)){}
    D3D11DiscardAliasLease(const D3D11DiscardAliasLease&)=delete;D3D11DiscardAliasLease& operator=(const D3D11DiscardAliasLease&)=delete;
    ~D3D11DiscardAliasLease(){if(const auto owner=pool.lock())owner->put(std::move(pair));}
};
struct DeferredGraphicsMap {
    // 免複製更名：這次（或同一內容上一次）WRITE_DISCARD 取得的配對；alias_recorded 表示換手命令已錄製（NO_OVERWRITE 接續寫同一配對，不再錄）。
    std::shared_ptr<D3D11DiscardAliasLease> alias;bool alias_recorded{};
    GraphicsView view;
    std::vector<std::uint8_t> bytes;
    std::uint64_t pointer{};
    std::uint32_t row{},image{};
};
// 立即 context 的繪製狀態快取：保留上次解析的 GraphicsDraw 與各槽位的原始客體指標，
// 繪製時只重新解析指標有變動的槽位，不再每次重建約 65 KB 的狀態與 816 個 view。
// 非弱綁定 context 持有已綁定物件的引用，物件不會在綁定中被銷毀；任何 D3D11 物件銷毀後整份重新解析，
// 避免解除綁定後同一位址建立的新物件沿用舊解析結果。
struct D3D11DrawCache {
    GraphicsDraw draw;
    std::uint64_t destroyed{UINT64_MAX};
    std::array<std::array<std::vector<std::uint64_t>,4>,6> stage_raw; // ConstantBuffers、ShaderResources、Samplers、UnorderedAccessViews。
    std::array<std::uint64_t,6> shaders{};
    std::array<bool,6> present{};
    std::vector<std::uint64_t> stream_raw,vertex_raw,target_raw;
    std::uint64_t layout{},index{},depth{},blend{},depth_state{},raster{};
    std::uint64_t ticket{}; // 最後一次以參照交給後端的命令序號（同步後端恆為 0）。
};
// 延遲內容的繪製快照池：錄製時從池中取一份快取物件，就地增量更新後直接當作唯讀快照交給命令清單（不再每次配置並複製約 70 KB）；
// 命令清單釋放最後一個引用時物件回到池尾。先進先出，下一幀第 i 次繪製多半拿到上一幀第 i 次用過的物件，增量最少。
// 池中物件仍持有上次綁定的資源引用，所以設上限；超過時直接釋放。X64ARM_D3D11_DEFERRED_DRAW_POOL=0 回到每次複製。
// 上限 2026-12-01 由 512 提高到 4096：Persona 5 Royal 把整個場景錄在延遲內容上（每幀約 3,200 次繪製），超過上限的每次繪製都要
// 新建並銷毀一份約 70 KB 的快照（每次約 5 µs、每幀 17 ms）。X64ARM_D3D11_DEFERRED_DRAW_POOL_LIMIT=<個數> 調整。
struct D3D11DeferredDrawPool {
    static inline const std::size_t limit=[] {const auto* text=std::getenv("X64ARM_D3D11_DEFERRED_DRAW_POOL_LIMIT");
        const auto value=text && *text?std::strtoull(text,nullptr,10):4096ULL;return static_cast<std::size_t>(std::clamp<unsigned long long>(value,1,65536));}();
    std::mutex mutex;std::deque<std::unique_ptr<D3D11DrawCache>> free;
    std::unique_ptr<D3D11DrawCache> acquire(){
        {std::lock_guard lock(mutex);if(!free.empty()){auto cache=std::move(free.front());free.pop_front();return cache;}}
        return std::make_unique<D3D11DrawCache>();
    }
    void release(std::unique_ptr<D3D11DrawCache> cache){
        std::unique_lock lock(mutex);
        if(free.size()<limit){free.push_back(std::move(cache));return;}
        lock.unlock(); // 解構可能釋放資源，不在鎖內進行。
    }
};
bool d3d11_deferred_draw_pool_enabled() noexcept {
    static const bool value=[] {const auto* text=std::getenv("X64ARM_D3D11_DEFERRED_DRAW_POOL");return !text || std::string_view(text)!="0";}();
    return value;
}
[[gnu::noinline]] RecordedGraphicsCommand recorded_draw_pooled(const std::shared_ptr<D3D11DeferredDrawPool>& pool,std::unique_ptr<D3D11DrawCache> cache){
    auto* const raw=cache.release();
    // 建構 shared_ptr 失敗時會以同一刪除器處理，物件照樣回到池中。
    std::shared_ptr<const GraphicsDraw> snapshot(&raw->draw,[pool,raw](const GraphicsDraw*){pool->release(std::unique_ptr<D3D11DrawCache>(raw));});
    return {[snapshot=std::move(snapshot)](NativeOpenGlContext& native){native.graphics_draw_shared(snapshot);},1,0};
}
// 固定名稱綁定的節點指標（8 個共用名稱＋6 stage 各 5 個名稱＋繪製狀態 5 個名稱，見 d3d11_setter_front_path.inc）。
using D3D11FixedBindings=std::array<std::vector<std::uint64_t>*,43>;
inline constexpr Guid on12_iid{0x73,0x1e,0x61,0x85,0xa9,0x70,0x0e,0x49,0x96,0x14,0xa9,0xe3,0x02,0x77,0x79,0x04};
// 只為交換鏈配置，避免每個資源或檢視都保留呈現佇列。
struct SwapPresentation {
    std::uint32_t width{},height{},latency{1};
    std::array<float,6> matrix{1,0,0,1,0,0};
    bool waitable{};
    std::uint64_t semaphore{};
    std::vector<std::shared_ptr<const std::atomic<bool>>> pending;
    std::shared_ptr<GraphicsResource> cropped;
    void retire(){
        std::erase_if(pending,[](const auto& done){return done->load(std::memory_order_acquire);});
    }
};
// 只有裝置內容和 D3D10 的狀態快照需要管線槽位，資源與檢視不持有它們。
// 統計物件會被已提交的命令捕捉，生命週期仍獨立於管線狀態。
struct D3D11PipelineState {
    std::array<std::uint32_t,32> strides{},offsets{};
    std::array<std::uint32_t,4> stream_offsets{};
    // D3D11.1 *SetConstantBuffers1：各 stage 14 槽的起始常數與常數數（單位 16 位元組），數量 0 表示整個緩衝。
    std::array<std::array<std::uint32_t,14>,6> constant_first{},constant_count{};
    std::array<std::shared_ptr<GraphicsResource>,6> linkage_constants;
    std::array<std::vector<std::uint8_t>,6> linkage_keys;
    // 多份輪流使用：Metal 命令執行緒可能仍以參照讀取先前繪製的那幾份（見 draw_state）。
    // 輪流使用的繪製狀態快取（平時份數見 d3d11_draw_cache_count；命令執行緒停在管線編譯時暫時擴充，見 d3d11_stream_prepare_draw）。
    std::vector<std::unique_ptr<D3D11DrawCache>> draw_caches;unsigned draw_slot{};
    std::unique_ptr<D3D11DrawCache> recording_stages; // 延遲內容目前的著色階段，各筆快照共用（見 d3d11_shared_stages）；其餘欄位不用。
    std::shared_ptr<GraphicsStreamStatistics> stream_statistics{std::make_shared<GraphicsStreamStatistics>()};
    std::shared_ptr<GraphicsPipelineStatistics> pipeline_statistics{std::make_shared<GraphicsPipelineStatistics>()};
    std::vector<std::uint64_t> pipeline_queries;
};
// 常數緩衝最後一次整份更新的內容。許多程式每次繪製都重送同一份常數；與目前內容相同的更新沒有可觀察的效果，略過後不必複製內容、
// 排入命令執行緒，也不必重新綁定。只用於只能當常數緩衝的 DEFAULT 緩衝：內容只會由 UpdateSubresource、Copy*、CopyStructureCount 與命令清單改變，
// 前三者以 forget() 作廢這一份，命令清單重播以 epoch 作廢全部。很少重複的緩衝連續幾次不同後暫停比對，一直不重複就暫停得更久，不為它們付出複製成本。
// 直接放在 Identity 內：暫停期間只碰更新本來就要讀寫的快取線。
class D3D11RepeatedUpdate {
public:
    static constexpr std::uint32_t limit=1024;
    static bool enabled() noexcept {
        static const bool value=[] {const auto* text=std::getenv("X64ARM_D3D11_REPEATED_UPDATES");return !text || std::string_view(text)!="0";}();
        return value;
    }
    void track(std::uint32_t size){size_=size;bytes_=std::make_unique_for_overwrite<std::uint8_t[]>(size);}
    // 回傳 true 表示與目前內容相同；否則記下新內容，呼叫端接著寫入。
    [[nodiscard]] bool same(std::span<const std::uint8_t> data,std::uint64_t epoch) noexcept {
        if(!size_)return false;
        if(paused_){--paused_;return false;}
        if(data.size()!=size_){known_=false;return false;}
        if(known_ && epoch_==epoch){
            if(!std::memcmp(bytes_.get(),data.data(),size_)){changes_=pauses_=0;return true;}
            if(++changes_==(pauses_?4:8)){changes_=0;paused_=static_cast<std::uint8_t>(32U<<pauses_);if(pauses_<2)++pauses_;known_=false;return false;}
        }
        std::memcpy(bytes_.get(),data.data(),size_);known_=true;epoch_=epoch;return false;
    }
    void forget() noexcept {known_=false;}
private:
    std::uint32_t size_{};bool known_{};std::uint8_t changes_{},paused_{},pauses_{};std::uint64_t epoch_{};std::unique_ptr<std::uint8_t[]> bytes_;
};
struct Identity {
    explicit Identity(Kind type):kind(type) {
        // 每個資源與檢視都有獨立身分。專屬資料只由對應身分持有，介面別名仍共用同一份。
        // 各組欄位（見結構尾端）由用得到的種類在此配置，其餘種類只在真的寫入時才配置。
        if(type<=Kind::EffectPass10)effect_fields.prepare();
        switch(type){
        case Kind::Context:pipeline=std::make_unique<D3D11PipelineState>();context_fields.prepare();query_fields.prepare();break;
        case Kind::StateBlock10:case Kind::ContextState:pipeline=std::make_unique<D3D11PipelineState>();context_fields.prepare();break;
        case Kind::Device:context_fields.prepare();swap_fields.prepare();video_fields.prepare();break;
        case Kind::SwapChain:swap_fields.prepare();break;
        case Kind::Query:case Kind::Predicate:case Kind::Fence:query_fields.prepare();break;
        case Kind::Reflection:case Kind::Reflection10_1:case Kind::ReflectionBuffer:case Kind::ReflectionVariable:case Kind::ReflectionType:reflection_fields.prepare();break;
        case Kind::Decoder:case Kind::View:case Kind::VideoEnumerator:case Kind::VideoProcessor:video_fields.prepare();break;
        case Kind::ClassLinkage:effect_fields->class_linkage=std::make_unique<LinkageState>();break;
        case Kind::ClassInstance:effect_fields->class_instance=std::make_unique<InstanceState>();break;
        case Kind::DataLoader:effect_fields->data_loader=std::make_unique<DataLoader>();break;
        case Kind::DataProcessor:effect_fields.prepare();break;
        default:break;
        }
        if(type==Kind::Sprite10)effect_fields->sprite_state=std::make_unique<SpriteState>();
        if(type==Kind::Font10)effect_fields->font_state=std::make_unique<FontState>();
    }
    std::unique_ptr<D3D11PipelineState> pipeline;
    struct LinkageState {
        std::map<std::pair<std::string,std::uint32_t>,std::pair<std::uint32_t,std::uint64_t>> instances;
        std::map<std::string,std::uint32_t> types;
        std::vector<std::shared_ptr<dxbc::Reflection>> shaders;
    };
    struct InstanceState {
        std::string name,type;
        std::array<std::uint32_t,8> desc{};
    };

    Kind kind{};
    bool api10{},predicate_value{},weak_bindings{};
    std::uint64_t pipeline_state_serial{};
    struct SpriteState : D3D10SpriteData { std::shared_ptr<Identity> saved; };
    struct FontState {
        std::uint64_t dc{},handle{};
        std::map<unsigned,std::array<std::int32_t,4>> glyph_bounds;
        D3dxFontDrawCache draw_cache;
    };
    // D3D10 裝置擁有私有內容。D3D11 僅記位址，內容反向持有裝置，銷毀前清除此欄。
    std::uint64_t immediate_context{};
    std::shared_ptr<NativeOpenGlContext> native;
    std::shared_ptr<GraphicsResource> resource;
    std::shared_ptr<GraphicsShader> shader;
    std::shared_ptr<GraphicsShader> normal_map_shader;
    std::shared_ptr<GraphicsSampler> sampler;
    GraphicsView graphics_view;
    std::vector<GraphicsElement> layout;
    std::map<std::string,std::vector<std::uint64_t>> bindings;
    // 前置快路徑的 bindings 節點快取：std::map 節點位址穩定，依名稱存取與快取指向同一向量。只建立在非弱綁定的 D3D11 裝置內容上
    //（D3D10 sprite 會整份換掉的是弱綁定內容）；bindings 整體被移走時（clear_bindings）要一併清掉。
    std::unique_ptr<D3D11FixedBindings> fixed_bindings;
    std::map<Guid,std::vector<std::uint8_t>> private_data;
    std::map<Guid,std::uint64_t> private_interfaces;
    std::vector<std::array<float,6>> viewports;
    std::vector<std::array<std::int32_t,4>> scissors;
    std::array<float,4> blend_factor{1,1,1,1};
    bool warp_adapter{}; // 配接器：EnumWarpAdapter 建立的 WARP 身分（見 display_identity::warp_adapter_description）。
    // 查詢物件持有 Begin／End 快照，內容另持有累計計數。
    struct QueryStatistics { GraphicsPipelineStatistics begin,end; };
    std::uint32_t topology{},index_format{42},index_offset{},sample_mask{UINT32_MAX},stencil_reference{},priority{},query_size{},context_type{};
    std::uint64_t window{},factory{},adapter{},frames{},draws{},dispatches{};
    std::vector<RecordedGraphicsCommand> commands;
    bool offered{};
    // staging 資源最後一次 GPU 存取（Copy*／UpdateSubresource／Unmap 上傳）的完成旗標，依序排在該命令之後。
    // Map 帶 D3D11_MAP_FLAG_DO_NOT_WAIT 時未完成即回 DXGI_ERROR_WAS_STILL_DRAWING；已完成的緩衝讀回不必等命令執行緒排空。
    std::shared_ptr<const std::atomic<bool>> gpu_fence;
    // STAGING 資源建立時沒有初始資料，之後也沒被 Copy*／UpdateSubresource 寫入或寫入型 Map：內容未定義（D3D11），
    // Map 直接回零填的區塊，不必等命令執行緒與 GPU 讀回。STAGING 不能綁到管線，GPU 寫入只來自複製目的。
    bool pristine{};
    D3D11RepeatedUpdate repeated_update;
    // 曾在延遲內容錄製過以這個 STAGING 資源為目的的複製：內容在 ExecuteCommandList 重播時才改變，
    // 之後的寫入型 Map 不再保留區塊（保留的區塊可能是重播之前的內容）。
    bool deferred_staging_write{};
    std::uint64_t flush_ticket{}; // 立即內容：最後一次非等待提交排入後的命令序號；不大於此值的命令都已被提交涵蓋。
    float min_lod{};

    std::uint64_t root{}, device{}, texture{}, current_view{}, mapped{}, lock_address{};
    // COM 引用計數所在的客體格位（見 reference_count）；建立根介面時配置。
    std::uint64_t counter{};
    // 管線／交換鏈保有的資源生命週期不計入客體 COM AddRef／Release 的回傳值。
    // 內部持有者只在 graphics_mutex 下修改；外部計數仍共用 resident AOT 的原子格位。
    std::uint32_t internal_references{};
    bool internal_texture{};
    std::uint32_t slice{}, creation_flags{}, feature_level{0xb000}, exception_mode{};
    struct SubresourceMap { std::uint64_t pointer{};std::size_t size{};std::uint32_t type{}; };
    // 每個 mip／array slice 的 CPU 映射獨立，不把整個資源當成單一鎖。
    std::map<std::uint32_t,SubresourceMap> subresource_maps;
    // DYNAMIC 資源的持久映射區塊（子資源 → 客體 heap 位址與大小）；保留在 allocations，資源釋放時一併歸還。
    struct PersistentMap { std::uint64_t pointer{};std::size_t size{}; };
    std::map<std::uint32_t,PersistentMap> persistent_maps;
    // DISCARD 免複製更名（見 D3D11DiscardAliasPool）：非空時 persistent_maps[0] 指向這個配對的客體位址（不在 allocations，不可 free_heap）。
    // rename_adopted：後端目前的內容就是這個配對（NO_OVERWRITE 的 Unmap 不必上傳）。rename_blocked：資源曾經由延遲內容寫入，不再更名。
    std::shared_ptr<D3D11DiscardAliasLease> rename_current;bool rename_adopted{},rename_blocked{};
    std::map<Kind,std::uint64_t> interfaces;
    std::vector<std::uint64_t> allocations;
    std::array<std::uint32_t,11> texture_desc{};
    std::vector<std::vector<std::uint8_t>> pixels;
    std::vector<std::uint64_t> generations;
    std::shared_ptr<GpuMemoryReservation> gpu_allocation;
    std::vector<std::uint8_t> desc, view_desc;
    bool hardware_protection{}; // ID3D11DeviceContext3
    bool protected_threads{};
    std::uint64_t sequence{}; // 解碼器的影格序號、遮蔽查詢用掉的槽數、編譯結果的大小。
    // ID3DX10／ID3DX11DataLoader：來源（1 檔案、2 記憶體、3 資源）、檔案路徑，以及 Decompress 回傳的資料位址與長度（檔案載入器的資料在 allocations 內）。
    struct DataLoader { std::uint32_t source{};std::string path;std::uint64_t data{},size{};bool loaded{},d3d10{}; };
    struct DataProcessor {
        bool info_only{},view{};
        std::uint64_t info_pointer{};
        std::vector<std::uint8_t> options;
        D3dxPreparedTexture prepared;
        std::optional<texture_image::Decoded> decoded;
    };
    // 以下各組只有特定種類的物件用得到；緩衝、貼圖、檢視與著色器數量最多，不為它們保留空間。
    struct EffectFields {
        std::shared_ptr<fx10::Program> effect;
        std::shared_ptr<fx10::Type> effect_type;
        const fx10::Annotation* effect_annotation{};
        std::vector<std::uint8_t> effect_annotation_data;
        std::uint64_t effect_owner{};
        std::uint32_t effect_variable{UINT32_MAX},effect_buffer{UINT32_MAX},effect_technique{UINT32_MAX},effect_pass{UINT32_MAX},effect_element{},effect_offset{};
        bool effect_valid{true},effect_optimized{},effect_anonymous{},effect_is_pool{};
        std::uint64_t effect_pool{};
        std::uint64_t effect_inline_shader{};
        std::map<std::string,std::uint64_t> effect_handles;
        std::shared_ptr<D3D10MeshData> mesh;
        std::unique_ptr<SpriteState> sprite_state;
        std::unique_ptr<FontState> font_state;
        std::unique_ptr<LinkageState> class_linkage;
        std::unique_ptr<InstanceState> class_instance;
        std::unique_ptr<DataLoader> data_loader;
        std::unique_ptr<DataProcessor> data_processor;
    };
    struct ReflectionFields {
        std::shared_ptr<dxbc::Reflection> reflection;
        std::map<std::string,std::uint64_t> reflection_strings;
        std::map<std::uint64_t,std::uint64_t> reflection_initials; // (常數緩衝<<32|變數) → 預設值區塊；GetDesc 每次回傳同一指標
        std::uint64_t reflection_owner{};
        std::uint32_t reflection_buffer{UINT32_MAX},reflection_variable{UINT32_MAX},reflection_offset{};
        const dxbc::Type* reflection_type{};
    };
    struct SwapFields {
        std::shared_ptr<SwapPresentation> presentation;
        std::vector<std::uint64_t> on12_refs;
        bool wrapped_acquired{},remote_window{},fullscreen{};
        std::uint32_t wrapped_in{},wrapped_out{};
        std::array<std::uint32_t,2> text_filter_size{1,1};
        // 交換鏈的完整前幀與下一幀；Present1 局部更新不能讀取未更新的 backbuffer 區域。
        std::shared_ptr<GraphicsResource> present_frame,present_spare;
        // 最後一次 Present 的 QPC 時間（10 MHz）、IDXGISwapChain1 背景色（DXGI_RGBA）與旋轉。
        std::uint64_t present_ticks{};std::array<std::uint8_t,16> background_color{};std::uint32_t rotation{1};
        bool composition{}; // CreateSwapChainForComposition：沒有 HWND，window 為合成層繫結的視窗（0 表示只保留後方緩衝供合成）。
        std::uint64_t fullscreen_output{};
        std::array<std::int32_t,4> windowed_rect{};
        std::uint32_t windowed_style{},windowed_ex_style{};
        std::optional<std::array<std::uint32_t,4>> windowed_insets;
        std::vector<std::uint8_t> target_mode;
        std::chrono::steady_clock::time_point present_trace{};
        std::uint64_t dxgi_layer{},dxgi_layer_storage{};
    };
    struct ContextFields {
        // 立即內容目前使用中的 ID3DDeviceContextState（內容持有參照；0 表示還沒切換過，使用裝置的預設狀態）。使用中的狀態存放在內容本身，
        // 切換出去才移到狀態物件。
        std::uint64_t active_state{};
        ShCubeShaders sh_cube_shaders;
        std::shared_ptr<D3D11DeferredDrawPool> deferred_draw_pool; // 延遲內容才建立。
        // 延遲內容的次要命令環（見 d3d11_command_stream.inc 的 D3D11DeferredStreams）：不在錄製執行緒上錄下的命令先放 side_commands，
        // 標記是當時環的 head，由錄製執行緒依序併入 commands。兩者都只在圖形鎖內存取。
        struct D3D11CommandStream* record_stream{};
        std::deque<std::pair<std::uint64_t,RecordedGraphicsCommand>> side_commands;
        std::map<std::pair<std::uint64_t,std::uint32_t>,DeferredGraphicsMap> deferred_maps;
    };
    struct QueryFields {
        std::unique_ptr<QueryStatistics> query_statistics;
        GraphicsStreamStatistics stream_begin;
        std::vector<std::uint8_t> query_data;
        bool query_active{},query_ready{},query_issued{}; // query_issued：建立後至少 End 過一次。
        // 事件查詢（D3D11_QUERY_EVENT）以後端完成旗標判定就緒，End 不等待 GPU。
        std::shared_ptr<const std::atomic<bool>> query_fence;
        std::shared_ptr<const GraphicsTimestampFuture> query_timestamp;
        // 遮蔽查詢：End 只記錄 fence 與取樣序號，GetData 在 fence 完成後才讀回可見度緩衝區。
        std::uint64_t query_pending_sequence{};
        std::uint32_t visibility_planned{}; // 遮蔽查詢可見度緩衝已排入清零的位元組數（Begin 歸零）。
        // 立即內容的 OCCLUSION 與 OCCLUSION_PREDICATE 查詢改用裝置內容共用的可見度池（d3d11_visibility_pool_enabled）：槽位只遞增不重用，
        // 池建立時已清零；查詢以 {緩衝, 起始位元組, 槽數} 記錄取樣範圍（池用完換新池時分段）。
        struct VisibilitySegment {std::shared_ptr<GraphicsResource> buffer;std::uint32_t base{},count{};};
        std::vector<VisibilitySegment> visibility_segments;
        std::shared_ptr<GraphicsResource> visibility_pool; // 裝置內容：目前的可見度池。
        std::uint32_t visibility_cursor{}; // 裝置內容：池內下一個可用位元組。
        bool visibility_pooled{}; // 查詢：本次 Begin 使用共用池。
        std::uint32_t query_polls{}; // GetData 連續輪詢仍未完成的次數；達門檻時的保底提交見 GetData，避免永不完成。
        std::uint64_t query_end_ticket{}; // 查詢：End 排入命令後的命令序號（0：同步後端，或延遲內容的 End 尚未重播）。
        // ID3D11Query1 的 ContextType、ID3D11Fence 已完成值與待觸發事件（值, 事件）。
        std::uint32_t query_context{};
        std::uint64_t fence_value{};std::vector<std::pair<std::uint64_t,std::uint64_t>> fence_events;GpuEventDelivery fence_delivery;
    };
    struct VideoFields {
        std::vector<video::DecodedFrame> video_frames;
        std::vector<std::uint8_t> config;
        // 影片處理器家族（d3d11_video_processor.inc）：Kind::View 的角色（0 解碼輸出、1 處理器輸入、2 處理器輸出）、
        // 處理器的狀態，以及裝置上各處理器共用的轉換核心（第一次 Blt 時建立）。
        std::uint32_t video_role{};
        std::shared_ptr<d3d11_video::State> video_processor;
        std::shared_ptr<std::shared_ptr<GraphicsShader>> video_shader;
        std::map<std::uint32_t,Buffer> buffers;
        std::unique_ptr<video::HardwareDecoder> codec;
        std::vector<std::vector<std::uint8_t>> parameter_sets;
        std::map<std::uint8_t,ReferenceSurface> reference_poc;
        bool frame_active{},submitted{};
    };
    ColdFields<EffectFields> effect_fields;
    ColdFields<ReflectionFields> reflection_fields;
    ColdFields<SwapFields> swap_fields;
    ColdFields<ContextFields> context_fields;
    ColdFields<QueryFields> query_fields;
    ColdFields<VideoFields> video_fields;
};
struct Object { Kind kind; std::shared_ptr<Identity> identity; };
Identity::SwapFields& fullscreen_fields(Identity& id){return *id.swap_fields.operator->();} // 見 graphics_fullscreen_window.inc
// COM 引用計數存放在客體記憶體：每個身分一格 32 位元（建立根介面時配置、初值 1），各介面物件 [this+指標寬] 指向它。
// x64 的 AddRef 與非最後一次 Release 由客體常式直接以原子指令完成（guest_thread_x64.s 的 ComBridgeAddRef／ComBridgeRelease），
// 宿主讀寫同一格也一律使用原子操作；格位不在可原生存取的單頁內時退回一般讀寫（此時沒有客體常式能同時存取）。
// 計數與增減的共用實作見 guest_reference_count.hpp（D3D12 物件沿用同一份）。
std::uint32_t reference_count(GuestMemory& memory,const Identity& id) {return detail::guest_reference::count(memory,id.counter);}
std::optional<std::uint32_t> adjust_references(GuestMemory& memory,const Identity& id,bool increment,std::uint32_t floor=0) {
    return detail::guest_reference::adjust(memory,id.counter,increment,floor);
}
// 先回填 BOOL，再檢查輸出指標，通過後才增加參照。兩個輸出都可以省略。
template<class Hold>
void write_fullscreen_state(GuestMemory& memory,const Identity& swap,std::uint64_t flag,std::uint64_t target,
                            std::uint8_t pointer_bits,Hold&& hold){
    if(flag)memory.store(GuestAddress{flag},32,swap.swap_fields->fullscreen?1:0);
    if(!target)return;
    memory.check(GuestAddress{target},pointer_bits/8,Access::Write);
    const auto output=swap.swap_fields->fullscreen?swap.swap_fields->fullscreen_output:0;
    if(output)hold(output);
    memory.store(GuestAddress{target},pointer_bits,output);
}
Guid read_guid(const GuestMemory& memory,std::uint64_t address) { Guid value{};memory.read(GuestAddress{address},value);return value; }
std::vector<std::uint8_t> read_bytes(const GuestMemory& memory,std::uint64_t address,std::size_t size) {
    std::vector<std::uint8_t> value(size);memory.read(GuestAddress{address},value);return value;
}
bool d3d11_direct_upload_enabled(){
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_DIRECT_UPLOAD");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// 映射鎖只保障本次呼叫。跨區段仍由 read 核對完整範圍及故障位置，
// 非同步後端在返回前必須複製或消費這段資料。
std::span<const std::uint8_t> d3d11_upload_bytes(const GuestMemory& memory,std::uint64_t address,
                                                 std::size_t size,std::vector<std::uint8_t>& storage,bool borrow){
    if(borrow && size){
        const auto bytes=memory.readable_prefix(GuestAddress{address},size);
        if(bytes.size()==size)return bytes;
    }
    storage=read_bytes(memory,address,size);
    return storage;
}
std::uint32_t word(std::span<const std::uint8_t> data,std::size_t at) {
    if(at+4>data.size())throw std::invalid_argument("D3D11 結構長度不足");
    std::uint32_t value=0;for(unsigned i=0;i<4;++i)value|=std::uint32_t{data[at+i]}<<(8*i);return value;
}
void put_word(std::vector<std::uint8_t>& data,std::size_t at,std::uint32_t value) {
    for(unsigned i=0;i<4;++i)data.at(at+i)=static_cast<std::uint8_t>(value>>(8*i));
}
// DXGI_SWAP_CHAIN_FULLSCREEN_DESC：RefreshRate、ScanlineOrdering、Scaling 取目標模式，Windowed 取目前全螢幕狀態。
// IDXGISwapChain1::GetFullscreenDesc 與 D3D12 交換鏈的 GetDesc（見 dxgi_display_swap_fullscreen_desc）共用。
std::vector<std::uint8_t> swap_fullscreen_desc(const Identity& swap) {
    std::vector<std::uint8_t> desc(20);
    std::copy_n(swap.swap_fields->target_mode.begin()+8,8,desc.begin());put_word(desc,8,word(swap.swap_fields->target_mode,20));put_word(desc,12,word(swap.swap_fields->target_mode,24));put_word(desc,16,swap.swap_fields->fullscreen?0:1);
    return desc;
}
std::vector<std::uint8_t> decoder_config() {
    std::vector<std::uint8_t> value(100);
    for(unsigned i=0;i<3;++i)std::copy(DXVA_NoEncrypt.begin(),DXVA_NoEncrypt.end(),value.begin()+i*16);
    put_word(value,48,2);value[96]=1;return value; // 未加密 H.264 short-slice／bitstream raw 2。
}
bool valid_decoder_desc(std::span<const std::uint8_t> value) {
    return value.size()==28 && std::equal(D3D11_DECODER_PROFILE_H264_VLD_NOFGT.begin(),D3D11_DECODER_PROFILE_H264_VLD_NOFGT.end(),value.begin()) &&
        word(value,16)>0 && word(value,16)<=4096 && word(value,20)>0 && word(value,20)<=4096 &&
        !(word(value,16)%2) && !(word(value,20)%2) && word(value,24)==103;
}
bool resource_kind(Kind k){return k==Kind::Texture || k==Kind::BufferObject || k==Kind::Texture1D || k==Kind::Texture3D;}
bool graphics_view_kind(Kind k){return k==Kind::ShaderResource || k==Kind::Unordered || k==Kind::RenderTarget || k==Kind::DepthView;}
bool resource_queries_enabled(){
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_RESOURCE_QUERIES");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// 與 guest_thread_x64.s 的 d3d11_query_cell 共用計數格，物件與裝置的引用關係確保
// 兩者在查詢期間有效。建立時才寫一次，無法無損表示時保留 0，交原服務完整處理。
void publish_resource_query(GuestMemory& memory,const Identity& id,const Identity& device) {
    const auto delta=static_cast<std::int64_t>(device.counter)-static_cast<std::int64_t>(id.counter);
    if(!delta || delta%16 || delta/16<INT32_MIN || delta/16>INT32_MAX)return;
    std::uint64_t payload=id.texture;
    if(id.kind==Kind::BufferObject){
        if(id.desc.size()!=24)return;
        const auto usage=word(id.desc,4),bind=word(id.desc,8),access=word(id.desc,12);
        const auto misc=word(id.desc,16),stride=word(id.desc,20);
        if(usage>3 || bind>255 || (access&~0x30000U) || misc>0x7ff || stride>0x1ff)return;
        const auto flags=bind|(usage<<8)|(access>>6)|(misc<<12)|(stride<<23);
        payload=word(id.desc,0)|(std::uint64_t{flags}<<32);
    }else if(!graphics_view_kind(id.kind) || !payload)return;
    memory.store(GuestAddress{id.counter+8},64,payload);
    memory.store(GuestAddress{id.counter+4},32,static_cast<std::uint32_t>(delta/16));
}
void write_texture_desc(GuestMemory& memory,const Identity& id,std::uint64_t output,bool extended){
    static_assert(std::endian::native==std::endian::little);
    if(extended){
        std::array<std::uint32_t,12> words{};
        std::copy(id.texture_desc.begin(),id.texture_desc.end(),words.begin());
        memory.write(GuestAddress{output},{reinterpret_cast<const std::uint8_t*>(words.data()),48});
    }else memory.write(GuestAddress{output},{reinterpret_cast<const std::uint8_t*>(id.texture_desc.data()),44});
}
bool child(Kind k) {
    switch(k){case Kind::ClassLinkage:case Kind::ClassInstance:case Kind::Context:case Kind::VideoContext:case Kind::Texture:case Kind::Texture1D:case Kind::Texture3D:case Kind::BufferObject:case Kind::Decoder:case Kind::View:case Kind::VideoEnumerator:case Kind::VideoProcessor:case Kind::ShaderResource:case Kind::Unordered:case Kind::RenderTarget:case Kind::DepthView:case Kind::VertexShader:case Kind::PixelShader:case Kind::ComputeShader:case Kind::GeometryShader:case Kind::HullShader:case Kind::DomainShader:case Kind::Layout:case Kind::Blend:case Kind::DepthState:case Kind::Raster:case Kind::Sampler:case Kind::Query:case Kind::Predicate:case Kind::CommandList:case Kind::ContextState:case Kind::Fence:return true;default:return false;}
}
}

// 編譯器重播只讀取已開啟 include 的快照；每次客體 Open 僅執行一次。
// guest callback 仍在原呼叫執行緒執行，不在原生編譯器內巢狀跑 CPU。
struct D3DCompileInclude {
    std::string filename,parent,name;
    bool local{},success{};
    std::uint64_t data{};
    std::vector<std::uint8_t> bytes;
};
struct D3DCompileOperation {
    WindowsServiceDescriptor service{};
    std::uint64_t id{},thread{},stack{},handler{},root_data{},scratch{};
    std::size_t total_bytes{};
    std::vector<std::uint8_t> source;
    std::vector<D3DCompileInclude> includes;
    std::optional<D3DCompileInclude> pending;
    std::optional<GraphicsCompilation> result;
    bool closing{},closed{},assembly_started{};
};

// COM 介面指標 → 物件。UE 每幀查表約 9 萬次（每次繪製十多次、每次狀態設定數次）；unordered_map 要取餘數再追指標，
// find_fast 先查直接對映快取，命中只需比對一次。快取存 iterator：插入造成 rehash 時全部清除，刪除時清掉對應項。
// find_fast 會寫快取，只可在持圖形鎖的路徑使用；未持鎖的路徑維持一般 find（不寫入）。
class D3D11ObjectTable : public std::unordered_map<std::uint64_t,Object> {
    using Base=std::unordered_map<std::uint64_t,Object>;
    static constexpr std::size_t cache_size=4096;
    struct Entry {std::uint64_t key{};Base::iterator value{};};
    mutable std::array<Entry,cache_size> cache_{};
    static std::size_t index(std::uint64_t key) noexcept {return static_cast<std::size_t>((key>>4)^(key>>16))&(cache_size-1);}
public:
    iterator find_fast(std::uint64_t key) {
        auto& entry=cache_[index(key)];
        if(key && entry.key==key)return entry.value;
        const auto found=Base::find(key);
        if(key && found!=Base::end())entry=Entry{key,found};
        return found;
    }
    const_iterator find_fast(std::uint64_t key) const {return const_cast<D3D11ObjectTable*>(this)->find_fast(key);}
    // 結構變動（插入、刪除）取獨占的 structure_；不持圖形鎖的查找（find_kind_unlocked）取共用鎖。worker 上的 CreateBuffer 會在只持
    // 映射共用鎖＋圖形鎖時插入，與同樣只持映射共用鎖的介面卡查詢（AdapterGetDesc、QueryVideoMemoryInfo）並行；持圖形鎖的查找不受影響。
    template<class... Arguments> auto emplace(Arguments&&... arguments){
        const std::unique_lock guard(structure_);
        const auto buckets=bucket_count();
        auto result=Base::emplace(std::forward<Arguments>(arguments)...);
        if(bucket_count()!=buckets)cache_.fill(Entry{});
        return result;
    }
    size_type erase(std::uint64_t key){
        const std::unique_lock guard(structure_);
        auto& entry=cache_[index(key)];if(entry.key==key)entry=Entry{};
        return Base::erase(key);
    }
    bool find_kind_unlocked(std::uint64_t key,Kind kind) const {
        const std::shared_lock guard(structure_);
        const auto found=Base::find(key);
        return found!=Base::end() && found->second.kind==kind;
    }
    // 交換鏈持有這個輸出。協調者持獨占映射鎖，查表只取結構讀鎖，不更新 find_fast 的快取。
    void hold_output_unlocked(GuestMemory& memory,std::uint64_t key) const {
        const std::shared_lock guard(structure_);
        const auto found=Base::find(key);
        if(found==Base::end() || found->second.kind!=Kind::Output || !found->second.identity)
            throw HostCallFault("DXGI 交換鏈輸出已釋放或位址無效");
        if(!adjust_references(memory,*found->second.identity,true))throw HostCallFault("D3D11 reference count 溢位");
    }
    // 硬體配接器（不含 WARP）：worker 上的配接器描述與顯存查詢只處理硬體配接器。
    bool find_hardware_adapter_unlocked(std::uint64_t key) const {
        const std::shared_lock guard(structure_);
        const auto found=Base::find(key);
        return found!=Base::end() && found->second.kind==Kind::Adapter && found->second.identity && !found->second.identity->warp_adapter;
    }
private:
    mutable std::shared_mutex structure_;
};
// 可能還有存活的共用貼圖：命令環據此決定 Flush 能不能排入（見 d3d11_stream_flush_waits）。交出控制代碼時設定，
// 處理 Flush 時發現全部釋放才清除。
std::atomic<bool>& d3d11_shared_handles_live() noexcept {static std::atomic<bool> value{};return value;}
struct D3D11SharedResource {std::weak_ptr<GraphicsResource> resource;std::weak_ptr<NativeOpenGlContext> producer;std::vector<std::uint8_t> desc;};
struct DxgiDeviceLayer {std::uint64_t initialize{},size{},create{};};
constexpr std::uint32_t dxgi_primary_layer=UINT32_MAX;
struct D3D11State {
    // 共用貼圖登錄。D3D9 的建立與開啟在協調者、D3D11 的 Flush 在 worker 或串流執行緒，可能同時存取：一律經下面三個方法。
    std::mutex shared_resources_mutex;std::map<std::uint32_t,D3D11SharedResource> shared_resources;
    std::optional<D3D11SharedResource> shared_resource(std::uint64_t handle){
        const std::lock_guard guard(shared_resources_mutex);
        const auto found=handle<=UINT32_MAX?shared_resources.find(static_cast<std::uint32_t>(handle)):shared_resources.end();
        return found==shared_resources.end()?std::nullopt:std::optional{found->second};
    }
    std::vector<std::shared_ptr<GraphicsResource>> live_shared_resources(){
        if(!d3d11_shared_handles_live().load(std::memory_order_acquire))return {};
        const std::lock_guard guard(shared_resources_mutex);std::vector<std::shared_ptr<GraphicsResource>> live;
        for(auto it=shared_resources.begin();it!=shared_resources.end();){
            if(auto resource=it->second.resource.lock()){live.push_back(std::move(resource));++it;}
            else it=shared_resources.erase(it);
        }
        if(live.empty())d3d11_shared_handles_live().store(false,std::memory_order_release);
        return live;
    }
    std::uint32_t share(const std::shared_ptr<GraphicsResource>& resource,
                        const std::shared_ptr<NativeOpenGlContext>& producer,const std::vector<std::uint8_t>& desc){
        const std::lock_guard guard(shared_resources_mutex);
        for(auto it=shared_resources.begin();it!=shared_resources.end();){
            const auto existing=it->second.resource.lock();
            if(!existing)it=shared_resources.erase(it);
            else if(existing==resource)return it->first;
            else ++it;
        }
        if(!next_shared_resource)throw std::bad_alloc{};
        const auto handle=next_shared_resource++;
        d3d11_shared_handles_live().store(true,std::memory_order_release);
        shared_resources.emplace(handle,D3D11SharedResource{resource,producer,desc});
        return handle;
    }
    std::map<std::uint32_t,DxgiDeviceLayer> device_layers;
    std::atomic<bool> guest_device_layer{};
    std::uint32_t next_shared_resource{0xa6000000};
    std::map<std::uint64_t,D3DCompileOperation> compilations;
    // D3D10Get*ShaderProfile 回傳的常駐字串（每個程序配置一次）。
    std::map<std::string,std::uint64_t> profile_strings;
    std::uint64_t next_compilation{};
    // 每個 D3D11 呼叫都以介面指標查表數次；順序不影響語義（迭代點皆為全體掃描或唯一匹配）。
    D3D11ObjectTable objects;
    // 與介面表在同一把圖形鎖下存取。延遲內容和介面別名不參與登記。
    std::uint64_t immediate_for(const Identity& device) const {
        static const bool indexed=[]{
            const auto* value=std::getenv("X64ARM_D3D11_IMMEDIATE_CONTEXT_INDEX");
            return !value || std::string_view(value)!="0";
        }();
        if(indexed)return device.immediate_context;
        for(const auto& [pointer,item]:objects)
            if(item.kind==Kind::Context && !item.identity->context_type && item.identity->device==device.root)return pointer;
        return 0;
    }
    std::map<std::pair<Kind,bool>,std::uint64_t> vtables;
    std::uint64_t hardware_sessions{}, decoded_frames{};
    std::string last_error;
    std::uint64_t graphics_draws{},graphics_dispatches{},graphics_frames{};
    // IDXGIOutput::TakeOwnership 的持有裝置（單一公開輸出）；ReleaseOwnership 或裝置釋放前保留。
    std::uint64_t output_owner{};bool output_owner_exclusive{};
    std::uint64_t linkage_draws{},linkage_cache_hits{},linkage_uploads{},linkage_readback_bytes{};
    std::uint64_t command_list_epoch{},repeated_updates{}; // 見 D3D11RepeatedUpdate。
    std::uint64_t destroyed_objects{},draw_cache_full{},draw_cache_incremental{},draw_cache_refresh{};
    std::uint64_t rejected_view_releases{};
    std::array<std::uint64_t,6> unmap_calls{},unmap_bytes{}; // 依 Map 類型累計上傳次數與位元組（診斷 X64ARM_TRACE_GRAPHICS_STATS）。
    std::uint64_t append_map_hits{};
    // 診斷：狀態設定前置快路徑完成與交回完整路徑的次數（見 d3d11_setter_front_path.inc）。
    std::uint64_t setter_front_hits{},setter_front_fallbacks{};
    std::uint64_t draw_front_hits{},draw_front_fallbacks{};
    // 診斷：遊戲內各 D3D11 方法建立後端資源的次數（隨 X64ARM_TRACE_GRAPHICS_STATS 輸出）。
    std::map<std::string,std::uint64_t,std::less<>> resource_creations;
    // 診斷（X64ARM_TRACE_D3D11_WORKER_CREATE=1，裝置銷毀時列出）：在 worker 上完成的貼圖建立與 STAGING 第一次寫入型對應次數。
    std::uint64_t worker_texture_creations{},worker_staging_maps{};
    // 診斷（X64ARM_TRACE_D3D11_LIFETIME=1）：最近的介面槽與映射區塊事件，查不到物件時列出（C 建立、D 延後釋放、S 結算、X 銷毀、
    // T 取槽、F 還槽、K 保留區塊、M 取區塊）。只在持圖形鎖的路徑記錄。
    struct LifetimeEvent {char what;bool local;std::uint64_t address,extra,thread;};
    std::array<LifetimeEvent,768> lifetime_events{};std::size_t lifetime_cursor{};
    static bool lifetime_trace() noexcept {static const bool enabled=std::getenv("X64ARM_TRACE_D3D11_LIFETIME")!=nullptr;return enabled;}
    void note(char what,std::uint64_t address,std::uint64_t extra,bool local,std::uint64_t thread) noexcept {
        if(!lifetime_trace())return;
        lifetime_events[lifetime_cursor++%lifetime_events.size()]=LifetimeEvent{what,local,address,extra,thread};
    }
    void dump_lifetime(std::uint64_t missing) const noexcept {
        if(!lifetime_trace())return;
        std::fprintf(stderr,"[d3d11_lifetime] missing=0x%llx events=%zu\n",static_cast<unsigned long long>(missing),lifetime_cursor);
        const auto count=std::min(lifetime_cursor,lifetime_events.size());
        for(std::size_t i=lifetime_cursor-count;i<lifetime_cursor;++i){
            const auto& e=lifetime_events[i%lifetime_events.size()];
            std::fprintf(stderr,"[d3d11_lifetime] %zu %c%s 0x%llx extra=0x%llx thread=0x%llx\n",i,e.what,e.local?"w":"c",
                static_cast<unsigned long long>(e.address),static_cast<unsigned long long>(e.extra),static_cast<unsigned long long>(e.thread));
        }
    }
    // D3D12 交換鏈的顯示身分（鍵為 D3D12 交換鏈的介面指標）：沒有 Metal 後端資源的 Kind::SwapChain 身分，只保存視窗、
    // 全螢幕狀態／輸出、目標模式與描述，讓 D3D12 交換鏈的 DXGI 顯示家族與 D3D11 交換鏈共用同一組處理器與狀態
    //（family "internal-d3d12-swap"，見 invoke_d3d11_full）。客體不會取得這個身分的介面指標；建立／銷毀只在完整服務路徑，
    // 讀取另在協調者本地路徑（同一執行緒）。
    std::map<std::uint64_t,std::shared_ptr<Identity>> display_swaps;
    // 本地協調服務中引用歸零的物件：延到下一次非本地 D3D11 呼叫再銷毀（銷毀會釋放 heap）。
    std::vector<std::pair<std::uint64_t,bool>> deferred_releases;
    // worker 上建立的延遲內容：次要命令環要改客體映射，留到協調者的下一個邊界才掛上（見 attach_record_stream）。
    std::vector<std::uint64_t> record_pending;
    std::size_t peak_interfaces{};
    // 介面物件與引用計數格（各 16 bytes 的客體 heap 區塊）：物件銷毀時保留在這裡，下一次建立介面直接取用並清零，
    // 不經 allocate_heap／free_heap 的空洞搜尋、頁計數與相鄰合併（雙人成行每幀約 40 次 CreateBuffer／Release，兩者約占協調者 2%）。
    // 區塊仍登錄為存活配置；最後一個 D3D11 物件釋放時全部歸還。上限 4096 個。X64ARM_D3D11_SLOT_REUSE=0 關閉。
    std::vector<std::uint64_t> free_slots;
    // 持久映射區塊（動態資源第一次 WRITE_DISCARD 對應配置的客體 heap 區塊）：資源銷毀或映射失效時依大小保留在這裡，下一次第一次對應
    // 同大小的子資源直接取用，不經 allocate_heap／free_heap（《崛起》繪製執行緒每幀數次建立 64 KiB 動態常數緩衝，協調者上每次配置約 68 µs）。
    // worker 只能從這裡取（不配置 heap），見 d3d11_local_eligible。區塊仍登錄為存活配置；最後一個 D3D11 物件釋放時全部歸還。
    // 每種大小最多 512 塊、總量 64 MiB、單塊 4 MiB 以下。X64ARM_D3D11_MAP_BLOCK_REUSE=0 關閉。
    std::unordered_map<std::size_t,std::vector<std::uint64_t>> map_blocks;
    std::size_t map_block_bytes{};
    // 曾建立 D3D11 裝置內容（立即或延遲）：worker 的 Map／Unmap 資格判定會在圖形鎖內讀 allocations_，只能在協調者持完整寫鎖時改動。
    // 只由協調者在建立內容物件時設定、不清除；D3D12 程式只經 DXGI 用到橋接層時保持 false（見 detail::d3d11_device_contexts）。
    std::atomic<bool> device_contexts{};
    std::shared_ptr<D3D11DiscardAliasPool> discard_aliases=std::make_shared<D3D11DiscardAliasPool>();
    // 程序結束時把每個 D3D11 裝置的 Metal 後端統計（draws、encoders、GPU 忙碌時間、CPU 等待）印到 stderr，
    // 供 CPU／GPU 瓶頸判斷；只讀統計字串，不改任何狀態。
    ~D3D11State(){
        try{
            for(const auto& [pointer,object]:objects)
                if(object.kind==Kind::Device && object.identity && object.identity->native && object.identity->root==pointer)
                    std::fprintf(stderr,"[d3d11_metal] device=0x%llx draws=%llu frames=%llu %s\n",static_cast<unsigned long long>(pointer),
                        static_cast<unsigned long long>(graphics_draws),static_cast<unsigned long long>(graphics_frames),object.identity->native->statistics().c_str());
        }catch(...){}
    }
};
std::shared_ptr<GraphicsResource> shared_graphics_texture(std::shared_ptr<D3D11State>& bridge,
    const std::shared_ptr<NativeOpenGlContext>& producer,const GraphicsResourceDesc& d,std::uint32_t& handle){
    if(!producer || d.dimension!=3 || d.levels!=1 || d.layers!=1 || d.samples!=1 || d.misc!=2)return {};
    if(handle){
        if(!bridge)return {};
        const auto found=bridge->shared_resource(handle);
        if(!found)return {};
        auto resource=found->resource.lock();
        if(!resource)return {};
        const auto& src=resource->desc;
        if(src.dimension!=d.dimension || src.width!=d.width || src.height!=d.height || src.levels!=1 ||
           src.layers!=1 || src.samples!=1 || src.format!=d.format || (src.bind&d.bind)!=d.bind || src.misc!=2)return {};
        if(auto owner=found->producer.lock())owner->graphics_flush(true);
        return resource;
    }
    if(!bridge)bridge=std::make_shared<D3D11State>();
    auto resource=producer->graphics_resource(d);
    if(!resource)return {};
    const std::array<std::uint32_t,11> fields{d.width,d.height,1,1,d.format,1,0,0,d.bind,0,d.misc};
    const auto* bytes=reinterpret_cast<const std::uint8_t*>(fields.data());
    handle=bridge->share(resource,producer,{bytes,bytes+sizeof(fields)});
    return resource;
}
// 顯示身分、模式與輸出只由協調者變更。未登記的交換鏈留在完整路徑。
bool WindowsServices::d3d12_swap_query_local(std::uint64_t swap) const {
    if(!d3d12_ || !d3d11_ || !runtime_.network.external_io)return false;
    const auto found=d3d11_->display_swaps.find(swap);
    if(found==d3d11_->display_swaps.end())return false;
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_LOCAL_DXGI_OUTPUT");return !value || std::string_view(value)!="0";}();
    return !found->second->swap_fields->fullscreen || (enabled && found->second->swap_fields->fullscreen_output);
}
namespace detail {
std::shared_ptr<void> host_anonymous_pages(std::size_t size); // windows_mapping.cpp
// 協調者本地 heap 的狀態寫鎖預檢（windows_services.cpp）用：已建立 D3D11 裝置內容時 worker 可能讀 allocations_。
bool d3d11_device_contexts(const D3D11State* bridge) noexcept {return bridge && bridge->device_contexts.load(std::memory_order_relaxed);}
// 通過 d3d12_swap_query_local 後仍在同一次協調者呼叫中，未放開映射鎖。
void dxgi_display_swap_query(const D3D11State& bridge,GuestMemory& memory,std::uint64_t swap,std::uint64_t flag,std::uint64_t target){
    write_fullscreen_state(memory,*bridge.display_swaps.at(swap),flag,target,64,
        [&](std::uint64_t output){bridge.objects.hold_output_unlocked(memory,output);});
}
// D3D12 交換鏈（windows_d3d12.cpp）讀取與同步其顯示身分，不建立物件、不碰後端。
// 取得目前的 DXGI_SWAP_CHAIN_FULLSCREEN_DESC（Windowed 反映實際全螢幕狀態）；沒有顯示身分時回 false。
bool dxgi_display_swap_fullscreen_desc(const D3D11State* bridge,std::uint64_t swap,std::array<std::uint8_t,20>& desc) noexcept {
    if(!bridge)return false;
    const auto found=bridge->display_swaps.find(swap);if(found==bridge->display_swaps.end())return false;
    try{const auto bytes=swap_fullscreen_desc(*found->second);std::copy(bytes.begin(),bytes.end(),desc.begin());return true;}
    catch(...){return false;}
}
// D3D12 的 ResizeBuffers 完成後同步緩衝描述（與 D3D11 的 ResizeBuffers 更新相同欄位：大小、格式、數量、旗標）；
// DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH 由 set_fullscreen 讀這份旗標。
void dxgi_display_swap_buffers(D3D11State* bridge,std::uint64_t swap,std::uint32_t width,std::uint32_t height,std::uint32_t format,std::uint32_t count,std::uint32_t flags) noexcept {
    if(!bridge)return;
    const auto found=bridge->display_swaps.find(swap);if(found==bridge->display_swaps.end() || found->second->desc.size()<72)return;
    auto& desc=found->second->desc;put_word(desc,0,width);put_word(desc,4,height);put_word(desc,16,format);put_word(desc,40,count);put_word(desc,64,flags);
}
}
namespace {
#include "d3d11_setter_front_path.inc"
#include "d3d11_draw_front_path.inc"
// 立即內容的 WRITE_NO_OVERWRITE 不換手，也不用產生新快照。此時串流已等過
// 同一資源的待處理命令，worker 已核對裝置、輸出頁並持有映射讀鎖與圖形鎖。
// 和一般 Map 共用 subresource_maps，跨執行緒 Unmap、別名及上傳仍走原流程。
bool d3d11_append_map(D3D11State& bridge,GuestMemory& memory,const WindowsCall& arg,bool x86){
    if(static_cast<std::uint32_t>(arg(3))!=5 || static_cast<std::uint32_t>(arg(2)) ||
       static_cast<std::uint32_t>(arg(4)))return false;
    const auto context=bridge.objects.find_fast(arg(0)),object=bridge.objects.find_fast(arg(1));
    if(context==bridge.objects.end() || context->second.kind!=Kind::Context || !context->second.identity ||
       context->second.identity->context_type || object==bridge.objects.end() || !object->second.identity)return false;
    auto& id=*object->second.identity;
    if(!id.resource || id.device!=context->second.identity->device || id.offered || !id.subresource_maps.empty())return false;
    const auto& d=id.resource->desc;
    if(d.dimension!=1 || !d.width || d.levels!=1 || d.layers!=1 || id.desc.size()<16 ||
       word(id.desc,4)!=2 || !(word(id.desc,12)&0x10000U))return false;
    const auto kept=id.persistent_maps.find(0U);
    if(kept==id.persistent_maps.end() || kept->second.size!=d.width || !kept->second.pointer ||
       (x86 && kept->second.pointer>UINT32_MAX))return false;
    const auto dest=arg(5);
    if(!dest)return false;
    const unsigned pointer_size=x86?4:8;
    auto output=memory.native_private_span(GuestAddress{dest},pointer_size+8,2);
    if(output.empty())return false;
    const auto pointer=kept->second.pointer;
    id.subresource_maps.emplace(0U,Identity::SubresourceMap{pointer,d.width,5U});
    const std::array<std::uint32_t,2> pitch{d.width,d.width};
    std::memcpy(output.data(),&pointer,pointer_size);
    std::memcpy(output.data()+pointer_size,pitch.data(),sizeof(pitch));
    ++bridge.append_map_hits;
    return true;
}
// 非等待提交的共用判斷。命令依序執行，序號 ticket 以前的命令已被先前的提交涵蓋（flush_ticket>=ticket）就不再提交：查詢的 fence
// 掛在排入當下的批次上，之後排入的任何提交都會送出該批次，完成回呼直接觸發旗標，不需要第二次提交。
// ticket 為 0 一律提交：同步後端序號恆為 0 無從判斷、延遲內容的 End 尚未重播，或呼叫端要求實際提交。
// graphics_sync_until(0) 不等待，只取回命令執行緒延後的例外（排入的提交本身不拋出；舊路徑在排空時拋出）。提交失敗時批次與中繼旗標仍留在
// 開啟中的批次，序號卻已前進，因此取回例外就作廢涵蓋紀錄，下一次判斷會重新提交（只用 DONOTFLUSH 輪詢者靠保底，不會一直略過）。
// X64ARM_D3D11_QUERY_FLUSH_SKIP=0 每次都提交（同引擎對照）。
void d3d11_flush_covering(const std::shared_ptr<Identity>& context,std::uint64_t ticket){
    static const bool query_flush_skip=[] {const auto* value=std::getenv("X64ARM_D3D11_QUERY_FLUSH_SKIP");return !value || std::string_view(value)!="0";}();
    try{context->native->graphics_sync_until(0);}catch(...){context->flush_ticket=0;throw;}
    if(query_flush_skip && ticket && context->flush_ticket>=ticket)return;
    context->native->graphics_flush(false);context->flush_ticket=context->native->graphics_ticket();
}
// 兩條派送路徑均在圖形鎖內核對立即內容及所屬裝置。查詢完成後可重讀，
// 再次 End 仍會換掉先前的完成旗標和序號。D3D10 透過轉接後的參數沿用此處。
template<class Arguments>
std::uint32_t d3d11_read_issued_query(GuestMemory& memory,const std::shared_ptr<Identity>& context,
    const std::shared_ptr<Identity>& query,std::uint32_t type,const Arguments& arg){
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    if(query->query_fields->query_fence && query->query_fields->query_fence->load(std::memory_order_acquire)){
        if(type==1 || type==5){
            // fence 已完成：只讀本查詢的取樣範圍，不等待同一緩衝上較新的批次，也不排空命令執行緒。
            std::uint64_t total=0;
            const auto add=[&](const std::shared_ptr<GraphicsResource>& buffer,std::uint32_t base,std::uint64_t count){
                if(!count)return;GraphicsView view{buffer};view.first=base;view.count=static_cast<std::uint32_t>(count*8);
                const auto samples=context->native->graphics_read_completed(view);
                for(std::size_t i=0;i<count && (i+1)*8<=samples.size();++i){std::uint64_t value=0;std::memcpy(&value,samples.data()+i*8,8);total+=value;}
            };
            if(query->query_fields->visibility_pooled)for(const auto& segment:query->query_fields->visibility_segments)add(segment.buffer,segment.base,segment.count);
            else add(query->resource,0,query->query_fields->query_pending_sequence);
            std::fill(query->query_fields->query_data.begin(),query->query_fields->query_data.end(),0);
            if(type==5)put_word(query->query_fields->query_data,0,total?1U:0U);else std::memcpy(query->query_fields->query_data.data(),&total,8);
        }
        if(type==4){
            // 可見度計數是通過深度／模板測試的樣本數（多重取樣時每樣本一計），作為像素著色器呼叫數；其餘欄位是 End 與 Begin 快照的差。
            std::uint64_t pixels=0;
            for(const auto& segment:query->query_fields->visibility_segments){
                if(!segment.count)continue;GraphicsView view{segment.buffer};view.first=segment.base;view.count=segment.count*8U;
                const auto samples=context->native->graphics_read_completed(view);
                for(std::size_t i=0;i<segment.count && (i+1)*8<=samples.size();++i){std::uint64_t value=0;std::memcpy(&value,samples.data()+i*8,8);pixels+=value;}
            }
            const auto& a=query->query_fields->query_statistics->begin;const auto& b=query->query_fields->query_statistics->end;
            const std::array<std::uint64_t,11> values{b.ia_vertices-a.ia_vertices,b.ia_primitives-a.ia_primitives,b.vs_invocations-a.vs_invocations,
                b.gs_invocations-a.gs_invocations,b.gs_primitives-a.gs_primitives,b.c_invocations-a.c_invocations,b.c_primitives-a.c_primitives,
                pixels,b.hs_invocations-a.hs_invocations,b.ds_invocations-a.ds_invocations,b.cs_invocations-a.cs_invocations};
            std::memcpy(query->query_fields->query_data.data(),values.data(),sizeof values);
        }
        query->query_fields->query_ready=true;query->query_fields->query_fence.reset();
    }
    if(query->query_fields->query_timestamp && query->query_fields->query_timestamp->done.load(std::memory_order_acquire)){
        const auto& stamp=query->query_fields->query_timestamp->value;
        if(type==2)std::memcpy(query->query_fields->query_data.data(),&stamp.ticks,8);
        else {std::memcpy(query->query_fields->query_data.data(),&stamp.frequency,8);put_word(query->query_fields->query_data,8,stamp.disjoint?1U:0U);}
        query->query_fields->query_ready=true;query->query_fields->query_timestamp.reset();
    }
    // D3D11 契約：未完成回 S_FALSE；GetData 沒帶 D3D11_ASYNC_GETDATA_DONOTFLUSH 才隱含提交，End 已被先前的提交涵蓋就不重複（見 d3d11_flush_covering）。
    // 連續輪詢 32 次仍未完成的保底，避免永不完成：沒帶旗標者實際提交一次（涵蓋提交曾失敗等未預期情況）；帶旗標者只在 End 尚未被任何提交涵蓋時
    // 提交，相當於 runtime 自行送出命令（Flush 文件），其餘輪詢不提交。X64ARM_D3D11_QUERY_DONOTFLUSH_BACKSTOP=0 帶旗標時完全不提交（可能如文件所述永遠未完成）。
    if(!query->query_fields->query_ready){
        static const bool donotflush_backstop=[] {const auto* value=std::getenv("X64ARM_D3D11_QUERY_DONOTFLUSH_BACKSTOP");return !value || std::string_view(value)!="0";}();
        const bool backstop=++query->query_fields->query_polls>=32U;
        static const bool trace_stall=std::getenv("X64ARM_TRACE_METAL_TIMESTAMP")!=nullptr;
        if(trace_stall && (query->query_fields->query_polls==1U || query->query_fields->query_polls==6U || backstop))std::fprintf(stderr,"[ts] getdata type=%u flags=%u polls=%u end=%llu flushed=%llu now=%llu ts=%p fence=%d\n",type,u32(4),query->query_fields->query_polls,
            static_cast<unsigned long long>(query->query_fields->query_end_ticket),static_cast<unsigned long long>(context->flush_ticket),static_cast<unsigned long long>(context->native->graphics_ticket()),
            static_cast<const void*>(query->query_fields->query_timestamp.get()),query->query_fields->query_fence?1:0);
        if(backstop)query->query_fields->query_polls=0;
        if(!(u32(4)&1U))d3d11_flush_covering(context,backstop?0:query->query_fields->query_end_ticket);
        else if(backstop && donotflush_backstop)d3d11_flush_covering(context,query->query_fields->query_end_ticket);
        return 1;
    }
    if(const auto data=arg(2)){
        if(u32(3)!=query->query_size)throw std::invalid_argument("D3D11 參數或狀態不合法：GetData");
        memory.write(GuestAddress{data},query->query_fields->query_data);
    }
    return 0;
}
}
namespace detail {
// 裝置上只新增物件的建立方法。
bool d3d11_device_creation_service(std::string_view symbol) noexcept {
    constexpr std::string_view names[]{"CreateBuffer","CreateTexture1D","CreateTexture2D","CreateTexture3D",
        "CreateShaderResourceView","CreateUnorderedAccessView","CreateRenderTargetView","CreateDepthStencilView","CreateInputLayout",
        "CreateVertexShader","CreateGeometryShader","CreateGeometryShaderWithStreamOutput","CreatePixelShader","CreateHullShader",
        "CreateDomainShader","CreateComputeShader","CreateBlendState","CreateDepthStencilState","CreateRasterizerState",
        "CreateSamplerState","CreateQuery","CreatePredicate","CreateCounter"};
    return std::find(std::begin(names),std::end(names),symbol)!=std::end(names);
}
}
bool d3d11_worker_create_service(std::string_view symbol) noexcept;
#include "d3d11_command_stream.inc"
void WindowsServices::discard_d3d_compile(GuestState& state,GuestMemory& memory,std::uint64_t key){
    if(!d3d11_)return;const auto at=d3d11_->compilations.find(key);if(at==d3d11_->compilations.end())return;
    if(at->second.scratch)(void)free_heap(memory,at->second.scratch,state);
    d3d11_->compilations.erase(at);
}
std::optional<std::uint32_t> WindowsServices::resume_d3d_compile(GuestState& state,GuestMemory& memory,std::uint64_t key,std::uint32_t value){
    if(!d3d11_ || !d3d11_->compilations.contains(key))throw HostCallFault("D3D include callback 缺少編譯狀態");
    auto& job=d3d11_->compilations.at(key);
    if(std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS"))std::fprintf(stderr,"[hlsl-include] callback=%s file=%s result=%08x\n",job.closing?"Close":"Open",job.pending?job.pending->filename.c_str():"",value);
    if(job.thread!=threads_.current)throw HostCallFault("D3D include callback 執行緒不符");
    if(job.closing){job.closed=true;job.closing=false;}
    else {
        if(!job.pending || !job.scratch)throw HostCallFault("D3D include Open 狀態不完整");
        auto include=std::move(*job.pending);job.pending.reset();
        const unsigned pointer_size=x86_?4U:8U;const auto width=static_cast<std::uint8_t>(pointer_size*8);
        if(!(value&0x80000000U)){
            include.data=memory.load(GuestAddress{job.scratch},width);
            const auto size=memory.load(GuestAddress{job.scratch+pointer_size},32);
            if(size>16U*1024U*1024U || job.total_bytes+size>64U*1024U*1024U || (size && !include.data))
                throw HostCallFault("D3D include Open 返回不合法的資料範圍");
            include.bytes=read_bytes(memory,include.data,static_cast<std::size_t>(size));include.success=true;
            job.total_bytes+=size;
        }
        if(!free_heap(memory,job.scratch,state))throw HostCallFault("D3D include callback 暫存被破壞");
        job.scratch=0;job.includes.push_back(std::move(include));
    }
    const auto service=job.service;return invoke_d3d11(state,memory,service);
}
bool WindowsServices::media_graphics_device(std::uint64_t pointer) const {
    if(!d3d11_)return false;const auto found=d3d11_->objects.find(pointer);
    return found!=d3d11_->objects.end() && found->second.identity->kind==Kind::Device && bool(found->second.identity->native);
}
std::optional<MediaSurface> WindowsServices::media_graphics_surface(std::uint64_t pointer,std::uint32_t index) const {
    if(!d3d11_)return {};const auto found=d3d11_->objects.find(pointer);
    if(found==d3d11_->objects.end() || found->second.identity->kind!=Kind::Texture)return {};
    const auto id=found->second.identity;MediaSurface result;
    if(id->resource){
        const auto& desc=id->resource->desc;if(index>=desc.levels*desc.layers || desc.samples!=1)return {};
        const auto level=index%desc.levels,width=std::max(1U,desc.width>>level),height=std::max(1U,desc.height>>level);
        const auto row=static_cast<std::uint64_t>(width)*(desc.format==103?1U:graphics_format_bytes(desc.format));
        const auto size=row*height*(desc.format==103?3U:2U)/2U;if(row>INT32_MAX || size>256U*1024U*1024U)return {};
        result.row_pitch=static_cast<std::uint32_t>(row);result.height=height;result.size=static_cast<std::uint32_t>(size);result.format=desc.format;
        GraphicsView view{id->resource,desc.format,level,1,index/desc.levels,1};const auto pitch=result.row_pitch,total=result.size;
        result.read=[id,view]{return id->native->graphics_read(view);};
        result.write=[id,view,pitch,total](std::span<const std::uint8_t> bytes){if(bytes.size()!=total)throw std::invalid_argument("MF surface 資料長度不符");id->native->graphics_write(view,bytes,pitch,total);};
    }else {
        if(index>=id->pixels.size() || id->texture_desc[4]!=103)return {};
        const auto width=id->texture_desc[0],height=id->texture_desc[1];const auto size=static_cast<std::uint64_t>(width)*height*3/2;if(size>256U*1024U*1024U)return {};
        result.row_pitch=width;result.height=height;result.size=static_cast<std::uint32_t>(size);result.format=103;
        result.read=[id,index,width,height,size]{
            if(!id->pixels[index].empty())return id->pixels[index];const auto& frame=id->video_fields->video_frames[index];
            if(!frame.native)return std::vector<std::uint8_t>(static_cast<std::size_t>(size));
            auto bytes=frame.native->copy_nv12();if(frame.width==width && frame.height==height)return bytes;
            if(frame.width>width || frame.height>height)throw std::invalid_argument("MF surface 的影格尺寸不符");std::vector<std::uint8_t> output(static_cast<std::size_t>(size));
            for(unsigned y=0;y<frame.height;++y)std::copy_n(bytes.begin()+static_cast<std::ptrdiff_t>(y*frame.width),frame.width,output.begin()+static_cast<std::ptrdiff_t>(y*width));
            for(unsigned y=0;y<frame.height/2;++y)std::copy_n(bytes.begin()+static_cast<std::ptrdiff_t>((frame.height+y)*frame.width),frame.width,output.begin()+static_cast<std::ptrdiff_t>((height+y)*width));return output;
        };
        result.write=[id,index,size](std::span<const std::uint8_t> bytes){if(bytes.size()!=size)throw std::invalid_argument("MF NV12 資料長度不符");id->pixels[index].assign(bytes.begin(),bytes.end());id->video_fields->video_frames[index]={};++id->generations[index];};
    }
    return result;
}

std::string WindowsServices::video_diagnostics() const {
    if(!d3d11_)return {};
    std::ostringstream out;
    if(d3d11_->rejected_view_releases)out<<"d3d11_rejected_resource_releases="<<d3d11_->rejected_view_releases<<'\n';
    out<<"video_backend=VideoToolbox hardware_sessions="<<d3d11_->hardware_sessions<<" decoded_frames="<<d3d11_->decoded_frames<<" live_interfaces="<<d3d11_->objects.size()<<" peak_interfaces="<<d3d11_->peak_interfaces<<'\n';
    if(d3d11_->graphics_draws || d3d11_->graphics_dispatches || d3d11_->graphics_frames)out<<"d3d11_backend=Metal draws="<<d3d11_->graphics_draws<<" dispatches="<<d3d11_->graphics_dispatches<<" frames="<<d3d11_->graphics_frames<<'\n';
    if(d3d11_->draw_cache_full || d3d11_->draw_cache_incremental)out<<"d3d11_draw_cache full="<<d3d11_->draw_cache_full<<" incremental="<<d3d11_->draw_cache_incremental<<" refresh="<<d3d11_->draw_cache_refresh<<" destroyed="<<d3d11_->destroyed_objects<<'\n';
    if(d3d11_->setter_front_hits || d3d11_->setter_front_fallbacks)out<<"d3d11_setter_front hits="<<d3d11_->setter_front_hits<<" fallbacks="<<d3d11_->setter_front_fallbacks<<'\n';
    if(d3d11_->draw_front_hits || d3d11_->draw_front_fallbacks)out<<"d3d11_draw_front hits="<<d3d11_->draw_front_hits<<" fallbacks="<<d3d11_->draw_front_fallbacks<<'\n';
    if(d3d11_->linkage_draws)out<<"d3d11_linkage draws="<<d3d11_->linkage_draws<<" cache_hits="<<d3d11_->linkage_cache_hits<<" uploads="<<d3d11_->linkage_uploads<<" readback_bytes="<<d3d11_->linkage_readback_bytes<<'\n';
    if(std::getenv("X64ARM_TRACE_GRAPHICS_LIFETIME"))for(const auto& [pointer,entry]:d3d11_->objects){const auto& id=*entry.identity;out<<"d3d11_live pointer="<<pointer<<" root="<<id.root<<" kind="<<static_cast<unsigned>(entry.kind)<<" counter=0x"<<std::hex<<id.counter<<std::dec<<" device="<<id.device<<" texture="<<id.texture<<"\n";}
    if(!d3d11_->last_error.empty())out<<"video_error="<<d3d11_->last_error<<'\n';
    return out.str();
}

std::span<const WindowsServiceDescriptor> d3d11_service_descriptors() {
    static constexpr WindowsServiceDescriptor table[]{
        #include "d3d10_descriptors.inc"
#include "d3d10_effect_descriptors.inc"
#include "d3d10_sprite_descriptors.inc"
#include "d3d10_mesh_descriptors.inc"
        {"d3d11.dll","D3D11CreateDeviceAndSwapChain",12},{"dxgi.dll","CreateDXGIFactory2",3},{"dxgi.dll","DXGIGetDebugInterface1",3},
        {"d3dx11_42.dll","D3DX11LoadTextureFromTexture",4},{"d3dx11_43.dll","D3DX11LoadTextureFromTexture",4},
        {"d3dx11_42.dll","D3DX11FilterTexture",4},{"d3dx11_43.dll","D3DX11FilterTexture",4},
        {"d3dx11_42.dll","D3DX11ComputeNormalMap",6},{"d3dx11_43.dll","D3DX11ComputeNormalMap",6},
        {"d3dx11_42.dll","D3DX11SHProjectCubeMap",6},{"d3dx11_43.dll","D3DX11SHProjectCubeMap",6},
        {"d3dx11_42.dll","D3DX11SaveTextureToFileA",4},{"d3dx11_42.dll","D3DX11SaveTextureToFileW",4},{"d3dx11_42.dll","D3DX11SaveTextureToMemory",5},
        {"d3dx11_43.dll","D3DX11SaveTextureToFileA",4},{"d3dx11_43.dll","D3DX11SaveTextureToFileW",4},{"d3dx11_43.dll","D3DX11SaveTextureToMemory",5},
        {"d3dx11_42.dll","D3DX11CompileFromFileA",11},
        {"d3dx11_42.dll","D3DX11CompileFromFileW",11},
        {"d3dx11_42.dll","D3DX11CompileFromMemory",13},
        {"d3dx11_42.dll","D3DX11CompileFromResourceA",13},
        {"d3dx11_42.dll","D3DX11CompileFromResourceW",13},
        {"d3dx11_43.dll","D3DX11CompileFromFileA",11},
        {"d3dx11_43.dll","D3DX11CompileFromFileW",11},
        {"d3dx11_43.dll","D3DX11CompileFromMemory",13},
        {"d3dx11_43.dll","D3DX11CompileFromResourceA",13},
        {"d3dx11_43.dll","D3DX11CompileFromResourceW",13},
        {"d3dx11_42.dll","D3DX11GetImageInfoFromFileA",4},
        {"d3dx11_42.dll","D3DX11GetImageInfoFromFileW",4},
        {"d3dx11_42.dll","D3DX11GetImageInfoFromMemory",5},
        {"d3dx11_42.dll","D3DX11GetImageInfoFromResourceA",5},
        {"d3dx11_42.dll","D3DX11GetImageInfoFromResourceW",5},
        {"d3dx11_42.dll","D3DX11CreateTextureFromFileA",6},
        {"d3dx11_42.dll","D3DX11CreateTextureFromFileW",6},
        {"d3dx11_42.dll","D3DX11CreateTextureFromMemory",7},
        {"d3dx11_42.dll","D3DX11CreateTextureFromResourceA",7},
        {"d3dx11_42.dll","D3DX11CreateTextureFromResourceW",7},
        {"d3dx11_42.dll","D3DX11CreateShaderResourceViewFromFileA",6},
        {"d3dx11_42.dll","D3DX11CreateShaderResourceViewFromFileW",6},
        {"d3dx11_42.dll","D3DX11CreateShaderResourceViewFromMemory",7},
        {"d3dx11_42.dll","D3DX11CreateShaderResourceViewFromResourceA",7},
        {"d3dx11_42.dll","D3DX11CreateShaderResourceViewFromResourceW",7},
        {"d3dx11_43.dll","D3DX11GetImageInfoFromFileA",4},
        {"d3dx11_43.dll","D3DX11GetImageInfoFromFileW",4},
        {"d3dx11_43.dll","D3DX11GetImageInfoFromMemory",5},
        {"d3dx11_43.dll","D3DX11GetImageInfoFromResourceA",5},
        {"d3dx11_43.dll","D3DX11GetImageInfoFromResourceW",5},
        {"d3dx11_43.dll","D3DX11CreateTextureFromFileA",6},
        {"d3dx11_43.dll","D3DX11CreateTextureFromFileW",6},
        {"d3dx11_43.dll","D3DX11CreateTextureFromMemory",7},
        {"d3dx11_43.dll","D3DX11CreateTextureFromResourceA",7},
        {"d3dx11_43.dll","D3DX11CreateTextureFromResourceW",7},
        {"d3dx11_43.dll","D3DX11CreateShaderResourceViewFromFileA",6},
        {"d3dx11_43.dll","D3DX11CreateShaderResourceViewFromFileW",6},
        {"d3dx11_43.dll","D3DX11CreateShaderResourceViewFromMemory",7},
        {"d3dx11_43.dll","D3DX11CreateShaderResourceViewFromResourceA",7},
        {"d3dx11_43.dll","D3DX11CreateShaderResourceViewFromResourceW",7},
        {"d3dcompiler_47.dll","D3DCompile",11},{"d3dcompiler_43.dll","D3DCompile",11},
        {"d3dcompiler_47.dll","D3DCompile2",14},{"d3dcompiler_47.dll","D3DCreateBlob",2},{"d3dcompiler_43.dll","D3DCreateBlob",2},
        {"d3dcompiler_47.dll","D3DDisassemble",5},{"d3dcompiler_43.dll","D3DDisassemble",5},
        {"d3dcompiler_46.dll","D3DDisassembleRegion",8},{"d3dcompiler_47.dll","D3DDisassembleRegion",8},
        {"d3dcompiler_46.dll","D3DGetTraceInstructionOffsets",7},{"d3dcompiler_47.dll","D3DGetTraceInstructionOffsets",7},
        {"d3dcompiler_47.dll","D3DPreprocess",7},{"d3dcompiler_43.dll","D3DPreprocess",7},{"d3dcompiler_47.dll","D3DSetBlobPart",7},{"d3dcompiler_47.dll","D3DGetBlobPart",5},{"d3dcompiler_43.dll","D3DGetBlobPart",5},
        {"d3dcompiler_46.dll","D3DStripShader",4},{"d3dcompiler_47.dll","D3DStripShader",4},{"d3dcompiler_43.dll","D3DStripShader",4},{"d3dcompiler_47.dll","D3DGetDebugInfo",3},{"d3dcompiler_43.dll","D3DGetDebugInfo",3},
        {"d3dcompiler_47.dll","D3DReadFileToBlob",2},{"d3dcompiler_47.dll","D3DWriteBlobToFile",3},{"d3dcompiler_47.dll","D3DCompileFromFile",9},
        {"d3dcompiler_47.dll","D3DAssemble",8},{"d3dcompiler_43.dll","D3DAssemble",8},
        {"d3d10.dll","D3D10CompileShader",10},{"d3d10.dll","D3D10CompileEffectFromMemory",9},{"d3d10.dll","D3D10GetShaderDebugInfo",3},
        {"d3d10.dll","D3D10GetVertexShaderProfile",1},{"d3d10.dll","D3D10GetPixelShaderProfile",1},{"d3d10.dll","D3D10GetGeometryShaderProfile",1},
        {"internal-d3d11","BlobPointer",1},{"internal-d3d11","BlobSize",1},
        {"internal-d3d11","DataLoaderLoad",1},{"internal-d3d11","DataLoaderDecompress",3},{"internal-d3d11","DataLoaderDestroy",1},
        {"internal-d3d11","DataProcessorProcess",3},{"internal-d3d11","DataProcessorCreateDeviceObject",2},{"internal-d3d11","DataProcessorDestroy",1},
#include "d3d11_graphics_descriptors.inc"
#include "d3d11_reflection_descriptors.inc"
        {"d3d11.dll","D3D11On12CreateDevice",10},{"internal-d3d11","CreateWrappedResource",7},
        {"internal-d3d11","AcquireWrappedResources",3},{"internal-d3d11","ReleaseWrappedResources",3},
        {"d3d11.dll","D3D11CreateDevice",10},{"dxgi.dll","CreateDXGIFactory",2},{"dxgi.dll","CreateDXGIFactory1",2},
        {"dxgi.dll","DXGID3D10CreateDevice",7},{"dxgi.dll","DXGID3D10RegisterLayers",2},
        {"d3d10core.dll","D3D10CoreCreateDevice",5},{"d3d10core.dll","D3D10CoreRegisterLayers",0},
        {"d3d11.dll","D3D11CoreCreateDevice",6},{"d3d11.dll","D3D11CoreRegisterLayers",0},
        {"d3d10.dll","D3D10RegisterLayers",0},{"d3d10_1.dll","D3D10RegisterLayers",0},
        {"internal-dxgi-layers","DxgiCreateLayerBase",7},{"internal-dxgi-layers","DxgiAttachLayer",3},
        {"internal-dxgi-layers","DxgiFinishLayerRelease",2},{"internal-dxgi-layers","DxgiCoreDevice",1},
        {"internal-d3d11","Unsupported",1},{"internal-d3d11","QueryInterface",3},{"internal-d3d11","AddRef",1},{"internal-d3d11","Release",1},
        {"internal-d3d11","GetDevice",2},{"internal-d3d11","CreateTexture2D",4},{"internal-d3d11","CheckFormatSupport",3},
        {"internal-d3d11","GetFeatureLevel",1},{"internal-d3d11","GetCreationFlags",1},{"internal-d3d11","GetDeviceRemovedReason",1},
        {"internal-d3d11","GetImmediateContext",2},{"internal-d3d11","Map",6},{"internal-d3d11","Unmap",3},
        {"internal-d3d11","CopySubresourceRegion",9},{"internal-d3d11","CopyResource",3},{"internal-d3d11","Flush",1},
        {"internal-d3d11","GetContextType",1},{"internal-d3d11","GetContextFlags",1},{"internal-d3d11","TextureGetDesc",2},
        {"internal-d3d11","ResourceGetType",2},{"internal-d3d11","CreateVideoDecoder",4},{"internal-d3d11","CreateVideoDecoderOutputView",4},
        {"internal-d3d11","GetVideoDecoderProfileCount",1},{"internal-d3d11","GetVideoDecoderProfile",3},
        {"internal-d3d11","CheckVideoDecoderFormat",4},{"internal-d3d11","GetVideoDecoderConfigCount",3},{"internal-d3d11","GetVideoDecoderConfig",4},
        {"internal-d3d11","GetDecoderBuffer",5},{"internal-d3d11","ReleaseDecoderBuffer",3},{"internal-d3d11","DecoderBeginFrame",5},
        {"internal-d3d11","DecoderEndFrame",2},{"internal-d3d11","SubmitDecoderBuffers",4},{"internal-d3d11","GetCreationParameters",3},
        {"internal-d3d11","ViewGetResource",2},{"internal-d3d11","ViewGetDesc",2},
#include "d3d11_video_processor_descriptors.inc"
        {"internal-d3d11","Enter",1},{"internal-d3d11","Leave",1},{"internal-d3d11","SetMultithreadProtected",2},{"internal-d3d11","GetMultithreadProtected",1},
        {"internal-d3d11","EnumOutputs",3},{"internal-d3d11","AdapterCheckInterfaceSupport",3},{"internal-d3d11","DxgiGetParent",3},{"internal-d3d11","EnumAdapters",3},{"internal-d3d11","FactoryGetCreationFlags",1},{"internal-d3d11","EnumAdapterByLuid",4,1U<<1},{"internal-d3d11","EnumWarpAdapter",3},{"internal-d3d11","FactoryCheckFeatureSupport",4},{"internal-d3d11","EnumAdapterByGpuPreference",5},{"internal-d3d11","RegisterAdaptersChangedEvent",3},{"internal-d3d11","UnregisterAdaptersChangedNotification",2},{"internal-d3d11","AdapterGetDesc",2},{"internal-d3d11","AdapterGetDesc1",2},{"internal-d3d11","AdapterGetDesc2",2},{"internal-d3d11","AdapterGetDesc3",2},
        {"internal-d3d11","QueryVideoMemoryInfo",4},{"internal-d3d11","SetVideoMemoryReservation",4,1U<<3},
        {"internal-d3d11","RegisterHardwareContentProtectionTeardownStatusEvent",3},{"internal-d3d11","UnregisterHardwareContentProtectionTeardownStatus",2},
        {"internal-d3d11","RegisterVideoMemoryBudgetChangeNotificationEvent",3},{"internal-d3d11","UnregisterVideoMemoryBudgetChangeNotification",2},{"internal-d3d11","FactoryIsCurrent",1}
    };
    return table;
}

// 能否在其他 worker 執行期間完成（見 resident_coordinated_service）：Win32／Win64 共用 WindowsCall ABI；排除
// 建立介面、命令列表與開啟執行緒保護（裝置鎖可能要排程等待）的裝置；延後銷毀清單過長時
// 改走全體靜止的完整服務，順便清空清單。只讀取物件表，不改任何狀態。
// worker（共用映射鎖）上 Map／Unmap 只在重用既有持久映射時合格：立即內容上的 WRITE_DISCARD／NO_OVERWRITE 沿用同一
// 客體區塊，Unmap 上傳後保留區塊，都不配置或釋放 heap（每幀數千次，是平行模式全體靜止的最大來源）。協調者
//（coordinator=true）持獨占映射鎖，可配置與釋放 heap，Map／Unmap 與寫入持久映射資源的複製都可本地完成。
// worker 上完成 CreateBuffer 與動態緩衝第一次 WRITE_DISCARD 對應（槽與映射區塊取自預備池，見 take_slot／map_blocks）。
// 《崛起》地熱谷繪製執行緒每幀數次建立 64 KiB 動態常數緩衝後第一次對應，原本兩者都要往返協調者（負載下各約 100 µs）。
// X64ARM_D3D11_WORKER_CREATE=0 關閉。
bool d3d11_worker_create_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_WORKER_CREATE");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// worker 上可完成的建立方法：緩衝與貼圖都只新增物件（後端建立資源不碰編碼狀態），介面槽取自預備池。貼圖另由 d3d11_local_eligible
// 排除視訊格式與共用／GDI 相容等旗標。貼圖預設仍交協調者：持續建立小型 STAGING 貼圖上傳 mip 的程式改在 worker 建立後，到達協調者的
// 建立呼叫消失，但幀率沒有可辨識的差別，所以只留作選用（X64ARM_D3D11_WORKER_CREATE_TEXTURE=1），由 d3d11_transient_texture Smoke 維持可用。
bool d3d11_worker_create_service(std::string_view symbol) noexcept {
    if(!d3d11_worker_create_enabled())return false;
    if(symbol=="CreateBuffer")return true;
    static const bool textures=[] {const auto* value=std::getenv("X64ARM_D3D11_WORKER_CREATE_TEXTURE");return value && std::string_view(value)=="1";}();
    return textures && (symbol=="CreateTexture1D" || symbol=="CreateTexture2D" || symbol=="CreateTexture3D");
}
// 客體 heap 記錄的配置大小：要求大小向上取 16 的倍數（allocate_heap 的 logical）。保留區塊以要求大小分類，核對存活時要用這個值，
// 否則非 16 倍數的區塊（例如 4×4 BC1／BC4 的 8 bytes）永遠放不回保留清單。
constexpr std::size_t d3d11_block_logical(std::size_t size) noexcept {return (std::max<std::size_t>(1,size)+15)&~std::size_t{15};}
// STAGING 資源寫入型對應的保留區塊（見 d3d11_graphics_handlers.inc 的 Map）。
bool d3d11_staging_persistent_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_STAGING_PERSISTENT");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// DISCARD 免複製更名（見 D3D11DiscardAliasPool）的開關、總量上限與資源資格。
bool d3d11_discard_alias_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_DISCARD_ALIAS");return !value || std::string_view(value)!="0";}();
    return enabled;
}
// 診斷：回收已銷毀後端的配對時印出數量（d3d11_discard_rename_reclaim Smoke 以此確認回收路徑）。
bool d3d11_discard_alias_trace() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_TRACE_D3D11_DISCARD_ALIAS");return value && *value && std::string_view(value)!="0";}();
    return enabled;
}
std::size_t d3d11_discard_alias_limit(bool x86) noexcept {
    static const long configured=[] {const auto* value=std::getenv("X64ARM_D3D11_DISCARD_ALIAS_LIMIT_MIB");return value && *value?std::strtol(value,nullptr,10):-1L;}();
    const auto megabytes=configured>=0?static_cast<std::size_t>(std::min(configured,x86?512L:16384L)):std::size_t{x86?64U:512U};
    return megabytes<<20;
}
bool d3d11_discard_alias_resource(const Identity& id,bool immediate=true) noexcept {
    if(!id.resource || (immediate && id.rename_blocked) || id.offered || id.desc.size()<16)return false;
    const auto& d=id.resource->desc;if(d.dimension!=1 || d.width<65536U)return false;
    std::uint32_t usage,bind;std::memcpy(&usage,id.desc.data()+4,4);std::memcpy(&bind,id.desc.data()+8,4);
    return usage==2U && !(bind&4U);
}
// 命令串流前端路徑（擁有者執行緒的持久 WRITE_DISCARD 直接在客體端完成）的開關。X64ARM_D3D11_STREAM_FRONT_MAP=0 關閉。
bool d3d11_stream_front_map_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_STREAM_FRONT_MAP");return !value || std::string_view(value)!="0";}();
    return enabled;
}
bool d3d11_map_block_reuse_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_MAP_BLOCK_REUSE");return !value || std::string_view(value)!="0";}();
    return enabled;
}
bool WindowsServices::d3d11_adapter(std::uint64_t object) const{
    if(!d3d11_)return false;return d3d11_->objects.find_hardware_adapter_unlocked(object);
}
// 診斷：X64ARM_TRACE_D3D11_FULL=1 時記下最近一次本地資格的拒絕原因（只供完整路徑統計）。
thread_local const char* d3d11_local_refusal=nullptr;
bool d3d11_local_reflection_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_LOCAL_D3D11_REFLECTION");return !value || std::string_view(value)!="0";}();
    return enabled;
}
namespace detail {bool local_query_enabled(unsigned family) noexcept;}
bool WindowsServices::d3d11_local_eligible(const GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service,bool coordinator) const try {
    d3d11_local_refusal="other";
    if(!d3d11_){d3d11_local_refusal="no-bridge";return false;}
    if(d3d11_->deferred_releases.size()>=256){d3d11_local_refusal="deferred-releases";return false;}
    const auto symbol=service.symbol;
    // 延遲命令清單的完成與重播（以及命令清單物件的引用計數）：協調者本地可配置／釋放 heap、立即銷毀物件，與本地 Create* 相同；
    // worker 上依下方條件完成（Fire Strike 每秒數千次，原本每次全停約 60 µs）。
    // GetImmediateContext：立即內容物件已存在時只加參考計數並回傳指標（Persona 5 Royal 每幀一次，原本每次全體靜止約 6～8 ms）；
    // 尚未建立時要配置物件，交回完整路徑。輸出頁不可為寫入時複製頁。
    if(symbol=="GetImmediateContext"){
        static const bool local_qi=[] {const auto* value=std::getenv("X64ARM_D3D11_LOCAL_QI");return !value || std::string_view(value)!="0";}();
        if(!local_qi)return false;
        const WindowsCall call(state,memory,service);
        const auto self=d3d11_->objects.find_fast(call(0));
        if(self==d3d11_->objects.end() || self->second.kind!=Kind::Device || !self->second.identity)return false;
        const auto out=call(1);
        if(!out || memory.is_copy_on_write(GuestAddress{out}) || memory.is_copy_on_write(GuestAddress{out+7}))return false;
        return d3d11_->immediate_for(*self->second.identity)!=0;
    }
    // QueryInterface：查詢貼圖／緩衝「自己的」介面（ID3D11Texture2D、ID3D11Buffer、ID3D11Resource）且該介面早已建立時，只加參考計數並
    // 回傳同一個指標，不配置也不建立包裝物件。Persona 5 Royal 標題每幀約 450 次，原本每次全體靜止。其餘（別種介面、D3D10、DXGI 層、
    // 尚未建立的介面）照舊交回完整路徑。X64ARM_D3D11_LOCAL_QI=0 關閉。
    if(symbol=="QueryInterface"){
        static const bool local_qi=[] {const auto* value=std::getenv("X64ARM_D3D11_LOCAL_QI");return !value || std::string_view(value)!="0";}();
        if(!local_qi)return false;
        const WindowsCall call(state,memory,service);
        // 診斷 X64ARM_TRACE_D3D11_QI=1：本地資格的拒絕原因（0 找不到物件 1 D3D10／效果池 2 DXGI 層 3 介面指標與身分種類不同 4 介面未建立
        // 5 輸出頁為寫入時複製 6 其他種類或 IID 7 通過），每 4000 次列一次累計。
        static const bool trace_qi=std::getenv("X64ARM_TRACE_D3D11_QI")!=nullptr;
        const auto verdict=[&](unsigned reason,bool accepted){
            if(trace_qi){static std::atomic<std::uint64_t> counts[8]{},total{};counts[reason].fetch_add(1,std::memory_order_relaxed);
                if(!(total.fetch_add(1,std::memory_order_relaxed)%4000)){std::fprintf(stderr,"[d3d11_qi_local]");for(unsigned n=0;n<8;++n)std::fprintf(stderr," r%u=%llu",n,static_cast<unsigned long long>(counts[n].load(std::memory_order_relaxed)));std::fprintf(stderr,"\n");}}
            return accepted;};
        const auto self=d3d11_->objects.find_fast(call(0));
        if(self==d3d11_->objects.end() || !self->second.identity)return verdict(0,false);
        const auto& id=*self->second.identity;
        if(id.api10 || id.effect_fields->effect_is_pool)return verdict(1,false);
        if(id.swap_fields->dxgi_layer)return verdict(2,false);
        if(id.kind!=self->second.kind)return verdict(3,false);
        if(!id.interfaces.contains(id.kind))return verdict(4,false);
        // 輸出指標所在頁不可是寫入時複製頁（共用映射鎖下不能私有化）。
        const auto out=call(2);
        if(!out || memory.is_copy_on_write(GuestAddress{out}) || memory.is_copy_on_write(GuestAddress{out+7}))return verdict(5,false);
        const auto guid=read_guid(memory,call(1));
        if(id.kind==Kind::Texture && (guid==IID_ID3D11Texture2D || guid==IID_ID3D11Resource))return verdict(7,true);
        if(id.kind==Kind::BufferObject && (guid==IID_ID3D11Buffer || guid==IID_ID3D11Resource))return verdict(7,true);
        // DXGI 介面卡／工廠查自己支援的介面（IDXGIAdapter～4、IDXGIFactory～7、IDXGIObject）與任一物件查 IUnknown：完整路徑的目標種類
        // 就是物件本身，上面已核對該介面早已建立，同樣只加參考計數回傳同一指標。
        // 有程式會大量反覆查 IDXGIAdapter3，每次都全停的成本可觀。
        if(guid==IID_IUnknown)return verdict(7,true);
        if(id.kind==Kind::Adapter && (dxgi_adapter_guid(guid) || guid==IID_IDXGIObject))return verdict(7,true);
        if(id.kind==Kind::Factory && (dxgi_factory_guid(guid) || guid==IID_IDXGIObject))return verdict(7,true);
        return verdict(6,false);
    }
    // SwapDeviceContextState：只在圖形鎖下交換狀態與增減參照。第一次切換要為裝置的預設狀態建立物件，交回完整路徑。
    if(symbol=="SwapDeviceContextState"){
        const WindowsCall call(state,memory,service);
        const auto self=d3d11_->objects.find_fast(call(0));
        if(self==d3d11_->objects.end() || self->second.kind!=Kind::Context || !self->second.identity || !self->second.identity->context_fields->active_state)return false;
    }
    // worker 上：FinishCommandList 只取預備槽建立命令清單物件（vtable 已快取、至少 6 個槽且頁面不是寫入時複製頁），
    // ExecuteCommandList 只在立即內容重播；釋放進延後清單。X64ARM_D3D11_COMMAND_LIST_WORKER=0 交回協調者本地路徑。
    if((symbol=="FinishCommandList" || symbol=="ExecuteCommandList") && !coordinator){
        static const bool worker_lists=[] {const auto* value=std::getenv("X64ARM_D3D11_COMMAND_LIST_WORKER");return !value || std::string_view(value)!="0";}();
        if(!worker_lists)return false;
        const WindowsCall call(state,memory,service);
        const auto self=d3d11_->objects.find_fast(call(0));if(self==d3d11_->objects.end() || self->second.kind!=Kind::Context || !self->second.identity)return false;
        if(symbol=="ExecuteCommandList"){if(self->second.identity->context_type)return false;}
        else{
            if(!self->second.identity->context_type || !d3d11_worker_create_enabled() || d3d11_->free_slots.size()<6 || !d3d11_->vtables.contains(std::pair{Kind::CommandList,false}))return false;
            for(std::size_t i=d3d11_->free_slots.size()-6;i<d3d11_->free_slots.size();++i)
                if(memory.is_copy_on_write(GuestAddress{d3d11_->free_slots[i]}) || memory.is_copy_on_write(GuestAddress{d3d11_->free_slots[i]+15}))return false;
        }
    }
    const WindowsCall arg(state,memory,service);
    const auto found=d3d11_->objects.find_fast(arg(0));if(found==d3d11_->objects.end())return false;
    // 著色器反射（ID3D11ShaderReflection 與其常數緩衝／變數／型別子介面）的查詢：只讀解析好的 DXBC 反射資料並寫回參數緩衝區，
    // 第一次取用的名稱字串、預設值與子介面才在協調者配置 heap（之後同一物件重複回傳同一指標）。不依賴裝置與命令串流，
    // 協調者持獨占映射鎖本地完成，不必全體靜止。仁王載入期間 GetDesc 等約 24 萬次、原本每次全停約 22 µs。
    // worker 不執行（可能配置 heap）。X64ARM_LOCAL_D3D11_REFLECTION=0 關閉。
    if(symbol.starts_with("Reflect")){
        if(!coordinator || !d3d11_local_reflection_enabled())return false;
        switch(found->second.kind){
        case Kind::Reflection:case Kind::Reflection10_1:case Kind::ReflectionBuffer:case Kind::ReflectionVariable:case Kind::ReflectionType:break;
        default:return false;
        }
        if(!found->second.identity || !found->second.identity->reflection_fields->reflection)return false;
        d3d11_local_refusal=nullptr;return true;
    }
    // 診斷：X64ARM_TRACE_D3D11_COORDINATED=1 統計到達協調者本地路徑的 Map／Unmap／CreateTexture2D 的資源型態與參數
    //（worker 已拒絕的呼叫），每 2^16 次與程序結束時列出前 24 名，用來判斷哪一類資源值得移到 worker 完成。只讀取。
    static const bool trace_coordinated=std::getenv("X64ARM_TRACE_D3D11_COORDINATED")!=nullptr;
    if(trace_coordinated && coordinator && (symbol=="Map" || symbol=="Unmap" || symbol=="CreateTexture2D")){
        struct Trace {
            std::mutex mutex;std::map<std::string,std::uint64_t> counts;std::uint64_t total{};
            ~Trace(){dump();}
            void dump(){
                std::vector<std::pair<std::string,std::uint64_t>> items(counts.begin(),counts.end());
                std::sort(items.begin(),items.end(),[](const auto& a,const auto& b){return a.second>b.second;});
                std::fprintf(stderr,"[d3d11_coordinated] total=%llu kinds=%zu\n",static_cast<unsigned long long>(total),items.size());
                for(std::size_t i=0;i<items.size() && i<24;++i)std::fprintf(stderr,"[d3d11_coordinated]   %llu %s\n",static_cast<unsigned long long>(items[i].second),items[i].first.c_str());
            }
        };
        static Trace trace;char text[224]{};
        if(symbol=="CreateTexture2D"){
            std::uint32_t d[11]{};
            try{for(unsigned i=0;i<11;++i)d[i]=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(1)+4*i},32));}catch(...){}
            std::snprintf(text,sizeof text,"CreateTexture2D %ux%u mips=%u array=%u fmt=%u usage=%u bind=0x%x cpu=0x%x misc=0x%x init=%d",
                d[0],d[1],d[2],d[3],d[4],d[7],d[8],d[9],d[10],arg(2)?1:0);
        }else{
            const auto resource=d3d11_->objects.find_fast(arg(1));
            const bool deferred=found->second.kind==Kind::Context && found->second.identity->context_type;
            if(resource==d3d11_->objects.end() || !resource->second.identity->resource)std::snprintf(text,sizeof text,"%s 無資源",symbol=="Map"?"Map":"Unmap");
            else{
                const auto& id=*resource->second.identity;const auto& d=id.resource->desc;
                const auto word=[&](std::size_t at){std::uint32_t value=0;if(id.desc.size()>=at+4)std::memcpy(&value,id.desc.data()+at,4);return value;};
                const auto sub=static_cast<std::uint32_t>(arg(2));
                // 緩衝描述：+4 Usage、+12 CPUAccess；Texture2D 描述：+28 Usage、+36 CPUAccess。
                const auto usage=d.dimension==1?word(4):word(28),cpu=d.dimension==1?word(12):word(36);
                std::snprintf(text,sizeof text,"%s %s dim=%u %ux%u fmt=%u usage=%u cpu=0x%x sub=%u type=%u flags=0x%x persistent=%d mapped=%d",
                    symbol=="Map"?"Map":"Unmap",deferred?"deferred":"immediate",d.dimension,d.width,d.height,d.format,usage,cpu,sub,
                    symbol=="Map"?static_cast<std::uint32_t>(arg(3)):0U,symbol=="Map"?static_cast<std::uint32_t>(arg(4)):0U,
                    id.persistent_maps.contains(sub)?1:0,id.subresource_maps.contains(sub)?1:0);
            }
        }
        const std::lock_guard lock(trace.mutex);++trace.counts[text];
        if(!(++trace.total&0xffffU))trace.dump();
    }
    // 著色器尚未編譯：交給背景編譯並回到完整服務路徑，由處理程式讓呼叫者等待後重試（見 d3d11_graphics_handlers.inc），
    // 不在持映射與圖形鎖的本地／worker 服務內轉譯（雙人成行走到新區域時每個約 106 ms，期間所有 D3D11 服務停住）。
    if(found->second.kind==Kind::Device && found->second.identity && found->second.identity->native && resident_context_key(state)!=present_thread_ &&
       (symbol=="CreateVertexShader" || symbol=="CreatePixelShader" || symbol=="CreateComputeShader" || symbol=="CreateGeometryShader" ||
        symbol=="CreateHullShader" || symbol=="CreateDomainShader") && arg(1) && arg(2)>0 && arg(2)<=16*1024*1024){
        const auto stage=symbol=="CreateVertexShader"?0U:symbol=="CreatePixelShader"?1U:symbol=="CreateComputeShader"?5U:symbol=="CreateGeometryShader"?2U:symbol=="CreateHullShader"?3U:4U;
        if(found->second.identity->native->graphics_shader_prefetch(stage,read_bytes(memory,arg(1),static_cast<std::size_t>(arg(2)))))return false;
    }
    // DXGI 介面卡的顯示記憶體預算查詢與保留：只讀寫自帶鎖的 GPU 額度池與參數指向的客體記憶體（電馭判客每秒約 500 次）。
    if(symbol=="QueryVideoMemoryInfo" || symbol=="SetVideoMemoryReservation")return found->second.kind==Kind::Adapter;
    if(!coordinator && (symbol=="CopyResource" || symbol=="CopySubresourceRegion" || symbol=="UpdateSubresource")){
        // 寫入目的資源會撤銷持久映射並釋放客體 heap；在任何副作用之前交回完整服務邊界。
        const auto destination=d3d11_->objects.find_fast(arg(1));
        if(destination!=d3d11_->objects.end() && !destination->second.identity->persistent_maps.empty())return false;
    }
    if(symbol=="Map" || symbol=="Unmap"){
        const auto resource=d3d11_->objects.find_fast(arg(1));
        if(found->second.kind==Kind::Context && found->second.identity->context_type){
            // 延遲內容：Map 的錄製區塊取自 map_blocks、Unmap 放回（見 d3d11_deferred_handlers.inc）。worker 上只在不必配置／釋放 heap 時完成：
            // Map 要有同大小且不是寫入時複製頁的保留區塊，Unmap 要放得回去；否則交回協調者本地路徑（配置 heap 並錄製命令）。
            // Fire Strike 錄製執行緒每秒數萬次，原本每次往返協調者。X64ARM_D3D11_DEFERRED_MAP_WORKER=0 恢復一律交回。
            if(resource==d3d11_->objects.end() || !resource->second.identity->resource)return false;
            if(!coordinator){
                static const bool deferred_worker=[] {const auto* value=std::getenv("X64ARM_D3D11_DEFERRED_MAP_WORKER");return !value || std::string_view(value)!="0";}();
                if(!deferred_worker || !d3d11_map_block_reuse_enabled())return false;
                const auto& context=*found->second.identity;const auto& id=*resource->second.identity;const auto& d=id.resource->desc;
                const auto index=static_cast<std::uint32_t>(arg(2));
                if(!d.levels || index>=d.levels*d.layers)return false;
                const auto found_map=context.context_fields->deferred_maps.find(std::pair{id.root,index});
                // 免複製更名：WRITE_DISCARD 有現成配對、NO_OVERWRITE／Unmap 沿用這個內容上的配對時，worker 不碰 heap 即可完成；
                // 沒有配對而池未滿時交協調者建立。判斷與 d3d11_deferred_handlers.inc 相同。
                const bool alias_mapped=found_map!=context.context_fields->deferred_maps.end() && found_map->second.alias;
                bool alias_path=false;
                if(symbol=="Map"){
                    const auto type=static_cast<std::uint32_t>(arg(3));
                    if(type==4 && !index && d3d11_discard_alias_enabled() && d3d11_discard_alias_resource(id,false)){
                        alias_path=d3d11_->discard_aliases->available(d.width,context.native);
                        if(!alias_path && !d3d11_->discard_aliases->full.load(std::memory_order_relaxed))return false;
                    }else if(type==5 && alias_mapped)alias_path=true;
                }else alias_path=alias_mapped && found_map->second.pointer==found_map->second.alias->pair.address;
                if(alias_path){}
                else if(symbol=="Map"){
                    const auto type=static_cast<std::uint32_t>(arg(3));if(type!=4 && type!=5)return false;
                    const auto level=index%d.levels;
                    const auto pitch=d.dimension==1?std::array{d.width,1U}:graphics_format_pitch(d.format,std::max(1U,d.width>>level),std::max(1U,d.height>>level));
                    const auto size=std::uint64_t{pitch[0]}*pitch[1]*std::max(1U,d.depth>>level);
                    if(!size || size>(std::uint64_t{4}<<20))return false;
                    const auto blocks=d3d11_->map_blocks.find(static_cast<std::size_t>(size));
                    if(blocks==d3d11_->map_blocks.end() || blocks->second.empty())return false;
                    const auto block=blocks->second.back();
                    if(memory.is_copy_on_write(GuestAddress{block}) || memory.is_copy_on_write(GuestAddress{block+size-1}))return false;
                }else{
                    if(found_map==context.context_fields->deferred_maps.end() || !found_map->second.pointer)return false;
                    const auto size=found_map->second.bytes.size();
                    if(!size || size>(std::size_t{4}<<20) || d3d11_->map_block_bytes+size>(std::size_t{64}<<20))return false;
                    const auto live=allocations_.find(found_map->second.pointer);if(live==allocations_.end() || live->second!=d3d11_block_logical(size))return false;
                    if(const auto blocks=d3d11_->map_blocks.find(size);blocks!=d3d11_->map_blocks.end() && blocks->second.size()>=512)return false;
                }
            }
        }else if(coordinator){
            // 立即內容上的對應：一般完整服務同樣在協調執行緒執行（讀回會等命令執行緒與 GPU）。
            if(found->second.kind!=Kind::Context || found->second.identity->context_type || resource==d3d11_->objects.end() ||
               !resource->second.identity->resource)return false;
        }else{
            if(found->second.kind!=Kind::Context || found->second.identity->context_type || resource==d3d11_->objects.end() ||
               !resource->second.identity->resource)return false;
            const auto& id=*resource->second.identity;const auto subresource=static_cast<std::uint32_t>(arg(2));
            const auto kept=id.persistent_maps.find(subresource);
            // DISCARD 免複製更名：worker 只取現成的配對（不變更客體映射、不釋放 heap）。資源已在更名模式而沒有可用配對，
            // 或資格已失效（要退回複製、配置 heap 區塊）時交協調者。判斷與 d3d11_graphics_handlers.inc 的 Map 相同。
            bool alias_ready=false;
            if(symbol=="Map" && static_cast<std::uint32_t>(arg(3))==4U && !subresource && d3d11_discard_alias_enabled() && (id.rename_current || d3d11_discard_alias_resource(id))){
                const bool front_caller=d3d11_stream_front_map_enabled() && d3d11_stream_ && !static_cast<std::uint32_t>(arg(4)) && id.resource->desc.width<=D3D11CommandStream::snapshot_item_limit &&
                    arg(0)==d3d11_stream_->context.load(std::memory_order_relaxed) && d3d11_stream_producer(*d3d11_stream_,x86_?state.fs_base:state.gs_base);
                const bool wanted=d3d11_discard_alias_resource(id) && (id.rename_current || !front_caller);
                alias_ready=wanted && d3d11_->discard_aliases->available(id.resource->desc.width,found->second.identity->native);
                // 沒有可用配對：已在更名模式要由協調者處理；還在複製模式時，池未滿就交協調者建立配對，池滿則留在 worker 照常複製。
                if(!alias_ready && (id.rename_current || (wanted && !d3d11_->discard_aliases->full.load(std::memory_order_relaxed))))return false;
                // 從複製模式切換要交回原本的 heap 區塊：放不進保留清單（keep_block 的條件）就交協調者釋放。
                if(alias_ready && !id.rename_current && kept!=id.persistent_maps.end()){
                    const auto size=kept->second.size;const auto live=allocations_.find(kept->second.pointer);const auto blocks=d3d11_->map_blocks.find(size);
                    if(!d3d11_map_block_reuse_enabled() || !size || size>(std::size_t{4}<<20) || d3d11_->map_block_bytes+size>(std::size_t{64}<<20) ||
                       live==allocations_.end() || live->second!=d3d11_block_logical(size) || (blocks!=d3d11_->map_blocks.end() && blocks->second.size()>=512))return false;
                }
            }
            if(kept==id.persistent_maps.end()){
                // 動態緩衝第一次 WRITE_DISCARD：同大小的保留區塊存在、頁面不是寫入時複製頁才在 worker 完成（不配置 heap）。
                // 規格檢查不符的呼叫交協調者，由完整檢查回報錯誤。
                if(symbol!="Map" || !d3d11_worker_create_enabled() || !d3d11_map_block_reuse_enabled())return false;
                static const bool persistent=[] {const auto* value=std::getenv("X64ARM_D3D11_PERSISTENT_MAP");return !value || std::string_view(value)!="0";}();
                static const bool discard=[] {const auto* value=std::getenv("X64ARM_GRAPHICS_DISCARD_RENAME");return !value || std::string_view(value)!="0";}();
                const auto type=static_cast<std::uint32_t>(arg(3)),flags=static_cast<std::uint32_t>(arg(4));
                const auto& d=id.resource->desc;
                const auto word=[&](std::size_t at){std::uint32_t value=0;if(id.desc.size()>=at+4)std::memcpy(&value,id.desc.data()+at,4);return value;};
                const std::size_t usage_at=d.dimension==1?4:d.dimension==2?16:d.dimension==4?20:28;
                if(word(usage_at)==3){
                    // 從未寫入的 STAGING 資源第一次寫入型對應：回零填的保留區塊（不讀回 GPU），區塊之後留作持久映射。
                    if(!d3d11_staging_persistent_enabled() || !persistent || type!=2 || flags || !id.pristine || id.offered || id.subresource_maps.contains(subresource) ||
                       !d.levels || subresource>=d.levels*d.layers || !(word(usage_at+8)&0x10000U))return false;
                    const auto level=subresource%d.levels;
                    const auto pitch=d.dimension==1?std::array{d.width,1U}:graphics_format_pitch(d.format,std::max(1U,d.width>>level),std::max(1U,d.height>>level));
                    const auto size=std::uint64_t{pitch[0]}*pitch[1]*std::max(1U,d.depth>>level);
                    if(!size || size>(std::uint64_t{4}<<20))return false;
                    const auto blocks=d3d11_->map_blocks.find(static_cast<std::size_t>(size));
                    if(blocks==d3d11_->map_blocks.end() || blocks->second.empty())return false;
                    const auto block=blocks->second.back();
                    if(memory.is_copy_on_write(GuestAddress{block}) || memory.is_copy_on_write(GuestAddress{block+size-1}))return false;
                }else{
                    if(!persistent || !discard || type!=4 || (flags&~0x100000U) || subresource || id.offered || id.subresource_maps.contains(0) ||
                       d.dimension!=1 || !d.width || id.desc.size()<16)return false;
                    if(word(4)!=2 || !(word(12)&0x10000U))return false;
                    if(!alias_ready){
                        const auto blocks=d3d11_->map_blocks.find(d.width);
                        if(blocks==d3d11_->map_blocks.end() || blocks->second.empty())return false;
                        const auto block=blocks->second.back();
                        if(memory.is_copy_on_write(GuestAddress{block}) || memory.is_copy_on_write(GuestAddress{block+d.width-1}))return false;
                    }
                }
            }else if(symbol=="Map"){
                const auto type=static_cast<std::uint32_t>(arg(3));
                if(type!=4 && type!=5){
                    // 已保留區塊的 STAGING 寫入型對應（不帶旗標）；其餘型態交協調者。
                    const auto& d=id.resource->desc;std::uint32_t usage=0;const std::size_t usage_at=d.dimension==1?4:d.dimension==2?16:d.dimension==4?20:28;
                    if(id.desc.size()>=usage_at+4)std::memcpy(&usage,id.desc.data()+usage_at,4);
                    if(type!=2 || usage!=3 || static_cast<std::uint32_t>(arg(4)) || !d3d11_staging_persistent_enabled() || id.offered || id.subresource_maps.contains(subresource))return false;
                }
            }
            else{const auto mapped=id.subresource_maps.find(subresource);if(mapped==id.subresource_maps.end() || mapped->second.pointer!=kept->second.pointer)return false;}
        }
    }
    // worker 上的 CreateBuffer：介面物件與引用計數格只取預備槽（take_slot），至少留 4 個且頁面不是寫入時複製頁。
    // 貼圖比照辦理（d3d11_worker_create_service）：視訊格式（103，另一條建立路徑）與共用、GDI 相容等雜項旗標交協調者；只留立方體與產生 mip。
    if(!coordinator && (symbol=="CreateBuffer" || symbol=="CreateTexture1D" || symbol=="CreateTexture2D" || symbol=="CreateTexture3D")){
        if(!d3d11_worker_create_service(symbol) || found->second.kind!=Kind::Device || d3d11_->free_slots.size()<4)return false;
        for(std::size_t i=d3d11_->free_slots.size()-4;i<d3d11_->free_slots.size();++i)
            if(memory.is_copy_on_write(GuestAddress{d3d11_->free_slots[i]}) || memory.is_copy_on_write(GuestAddress{d3d11_->free_slots[i]+15}))return false;
        if(symbol!="CreateBuffer"){
            const auto desc=arg(1);if(!desc)return false;
            const unsigned format_at=symbol=="CreateTexture1D"?12U:16U,misc_at=symbol=="CreateTexture1D"?28U:symbol=="CreateTexture3D"?32U:40U;
            if(static_cast<std::uint32_t>(memory.load(GuestAddress{desc+format_at},32))==103U)return false;
            if(static_cast<std::uint32_t>(memory.load(GuestAddress{desc+misc_at},32))&~5U)return false;
        }
    }
    // 交換鏈的全螢幕狀態查詢（UE 每幀一次）只讀狀態。同時要取回輸出時，視窗模式只寫回空指標；全螢幕要增加輸出物件的參照，
    // 只在協調者本地完成。
    if(symbol=="GetFullscreenState"){
        if(found->second.kind!=Kind::SwapChain)return false;
        if(!arg(2))return true;
        const auto& swap=*found->second.identity;
        return detail::local_query_enabled(16) && (!swap.swap_fields->fullscreen || !swap.swap_fields->fullscreen_output || (coordinator && d3d11_->objects.contains(swap.swap_fields->fullscreen_output)));
    }
    // 交換鏈描述同樣只讀狀態並寫回參數緩衝區；呈現次數要等已排入的命令完成，只在協調者（已先清空命令串流）本地完成。
    // 無效指標與種類不符交完整路徑回報。
    if(symbol=="SwapGetDesc" || symbol=="SwapGetDesc1" || symbol=="GetFullscreenDesc" || symbol=="GetHwnd" || symbol=="GetRotation" ||
       symbol=="GetBackgroundColor" || symbol=="GetLastPresentCount")
        return detail::local_query_enabled(16) && found->second.kind==Kind::SwapChain && arg(1) && (coordinator || symbol!="GetLastPresentCount");
    // DXGI 工廠的 IsCurrent 只核對物件後回 TRUE（介面卡集合不會變動），不改狀態、不持參照；D3D12 遊戲主迴圈每幀一次，
    // 原本每次全停（《古墓奇兵：暗影》中畫質 4 vCPU 每次約 52～87 µs）。
    if(symbol=="FactoryIsCurrent")return found->second.kind==Kind::Factory;
    // 只限裝置、裝置內容、資源與 view、著色器、佈局、狀態物件、查詢、class linkage 與命令列表；交換鏈、工廠、輸出、
    // DXGI 裝置、多執行緒鎖、反射與 D3D10 物件仍走完整服務。
    switch(found->second.kind){
    case Kind::Device:case Kind::Context:case Kind::Texture:case Kind::BufferObject:case Kind::Texture1D:case Kind::Texture3D:
    case Kind::ShaderResource:case Kind::Unordered:case Kind::RenderTarget:case Kind::DepthView:
    case Kind::VertexShader:case Kind::PixelShader:case Kind::ComputeShader:case Kind::GeometryShader:case Kind::HullShader:case Kind::DomainShader:
    case Kind::Layout:case Kind::Blend:case Kind::DepthState:case Kind::Raster:case Kind::Sampler:case Kind::Query:case Kind::Predicate:
    case Kind::ClassLinkage:case Kind::ClassInstance:break;
    case Kind::CommandList:{
        static const bool command_lists=[] {const auto* value=std::getenv("X64ARM_LOCAL_COMMAND_LISTS");return !value || std::string_view(value)!="0";}();
        if(!command_lists)return false;break;}
    default:return false;
    }
    const auto& id=*found->second.identity;
    if(id.api10){d3d11_local_refusal="api10";return false;}
    const auto device=id.device?d3d11_->objects.find_fast(id.device):found;if(device==d3d11_->objects.end()){d3d11_local_refusal="no-device";return false;}
    if(device->second.identity->protected_threads && device->second.identity->lock_address){d3d11_local_refusal="multithread-protected";return false;}
    d3d11_local_refusal=nullptr;return true;
}catch(const MemoryFault&){d3d11_local_refusal="fault";return false;}catch(const HostCallFault&){d3d11_local_refusal="fault";return false;}
// 診斷 X64ARM_TRACE_D3D11_LOCAL_REFUSAL=1：協調者本地 D3D11 路徑拒絕（之後走全體靜止）的方法與原因統計，每 500 次列出前幾名。
namespace detail {
void d3d11_note_local_refusal(std::string_view symbol){
    static const bool trace=std::getenv("X64ARM_TRACE_D3D11_LOCAL_REFUSAL")!=nullptr;
    if(!trace)return;
    static std::mutex mutex;static std::map<std::string,std::uint64_t> counts;static std::uint64_t total=0;const std::lock_guard lock(mutex);
    ++counts[std::string(symbol)+":"+(d3d11_local_refusal?d3d11_local_refusal:"eligible")];
    if(!(++total%500)){std::vector<std::pair<std::uint64_t,std::string>> rows;for(const auto& [k,v]:counts)rows.emplace_back(v,k);std::sort(rows.rbegin(),rows.rend());
        std::string line;for(std::size_t n=0;n<std::min<std::size_t>(rows.size(),10);++n)line+=" "+rows[n].second+"="+std::to_string(rows[n].first);
        std::fprintf(stderr,"[d3d11_local_refusal]%s\n",line.c_str());}
}
}
GraphicsMutex& WindowsServices::graphics_mutex() noexcept {static GraphicsMutex value;return value;}
bool WindowsServices::dxgi_guest_layers() const noexcept {
    return d3d11_ && d3d11_->guest_device_layer.load(std::memory_order_relaxed);
}
// 前置快速路徑：完整分派函式內聯了上百個方法與數十個繪製狀態暫存物件，堆疊框架很大，每次呼叫都要逐頁探測
// 堆疊與初始化；遊戲內 D3D11 呼叫約八成是 COM AddRef／Release 與 GetDesc（DQ3 每秒十餘萬次），在進入完整函式前
// 以相同語義完成：AddRef 與非最後一次 Release 只改引用計數；GetDesc 只把建立時保存的描述寫回客體，並遵守
// 多執行緒保護裝置的鎖（被其他執行緒持有時交回完整路徑等待）。其餘情況（找不到物件、最後一次 Release 需要銷毀、
// 延後銷毀清單待處理、比對模式）一律交給完整路徑，例外與錯誤回報不變。X64ARM_D3D11_FRONT_PATH=0 關閉。
// IA／*Set* 狀態設定同樣先走前置路徑（d3d11_setter_front_path.inc）；X64ARM_D3D11_SETTER_FRONT_PATH=0 只關閉這一段。
std::optional<std::uint32_t> WindowsServices::invoke_d3d11(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    static const bool front_path=[] {const auto* value=std::getenv("X64ARM_D3D11_FRONT_PATH");return !value || std::string_view(value)!="0";}();
    static const bool setter_front_path=[] {const auto* value=std::getenv("X64ARM_D3D11_SETTER_FRONT_PATH");return front_path && (!value || std::string_view(value)!="0");}();
    static const bool draw_front_path=[] {const auto* value=std::getenv("X64ARM_D3D11_DRAW_FRONT_PATH");return front_path && (!value || std::string_view(value)!="0");}();
    const auto symbol=service.symbol;
    // 狀態設定、繪製與緩衝更新的前置路徑；回傳 true 表示已完成並返回客體。
    const auto front_call=[&]()->bool {
        if(const auto setter=setter_front_path?d3d11_setter_method(service):D3D11SetterMethod{};setter.kind!=D3D11Setter::None && d3d11_ && service.family=="internal-d3d11"){
            std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
            auto& bridge=*d3d11_;
            if(runtime_.network.external_io && (graphics_local() || bridge.deferred_releases.empty())){
                const WindowsCall arg(state,memory,service);
                if(d3d11_setter_front_path(bridge,memory,arg,[&](std::uint64_t at,std::uint8_t bits){return memory.load(GuestAddress{at},bits);},setter,x86_)){++bridge.setter_front_hits;arg.return_to(state,0);return true;}
                ++bridge.setter_front_fallbacks;
            }
        }
        if(const auto method=draw_front_path?d3d11_draw_method(service):D3D11DrawMethod::None;method!=D3D11DrawMethod::None && d3d11_ && service.family=="internal-d3d11"){
            std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
            auto& bridge=*d3d11_;
            if(runtime_.network.external_io && (graphics_local() || bridge.deferred_releases.empty())){
                const WindowsCall arg(state,memory,service);
                std::array<std::uint64_t,6> values{};for(unsigned i=0;i<std::min<unsigned>(service.arguments,values.size());++i)values[i]=arg(i);
                // 繪製不碰客體記憶體，卻可能等命令執行緒：通過資格後放開 worker 持有的映射共用鎖，寫者不必等這段（否則所有 worker 服務都跟著等）。
                // 返回位址先讀好；x86 由 return_to 處理堆疊參數，維持持鎖。
                auto* const guard=x86_?nullptr:detail::d3d11_worker_mapping_guard();std::uint64_t return_target=0;
                const auto release_mapping=[&]{if(guard){return_target=memory.load(GuestAddress{state.reg(Gpr::Rsp)},64);guard->unlock();}};
                const bool done=!d3d11_front_exception && d3d11_draw_front_path(bridge,values,method,symbol,release_mapping);
                if(done){
                    ++bridge.draw_front_hits;
                    if(guard && !guard->owns_lock()){state.rip=GuestAddress{return_target};state.reg(Gpr::Rax)=0;state.reg(Gpr::Rsp)+=8;}
                    else arg.return_to(state,0);
                    return true;
                }
                ++bridge.draw_front_fallbacks;
                if(guard && !guard->owns_lock())throw detail::D3D11RelockMapping{};
            }
        }
        if(front_path && symbol=="UpdateSubresource" && d3d11_ && service.family=="internal-d3d11" && !d3d11_front_exception){
            std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
            auto& bridge=*d3d11_;
            if(runtime_.network.external_io && (graphics_local() || bridge.deferred_releases.empty())){
                const WindowsCall arg(state,memory,service);
                const auto bytes=[&](std::uint64_t at,std::size_t size){return memory.readable_prefix(GuestAddress{at},size);};
                if(d3d11_update_front_path(bridge,bytes,std::array{arg(0),arg(1),arg(2),arg(3),arg(4)})){arg.return_to(state,0);return true;}
            }
        }
        return false;
    };
    // 本地路徑（worker、協調者本地、串流執行緒）不經下面的排空、統計與建立類轉接，直接先試；每幀上萬次的呼叫不必逐一比對那些名稱。
    const bool front_tried=graphics_local() && d3d11_ && service.family=="internal-d3d11" && !dxgi_guest_layers();
    if(front_tried && front_call())return std::nullopt;
    if(dxgi_guest_layers() &&
       service_callback::completed(this,threads_.current,"DXGI 聚合物件",state))
        return nested_continuation(state,memory,"DXGI 聚合物件",[](GuestState&,GuestMemory&)
            ->service_callback::Task<std::optional<std::uint32_t>>{throw HostCallFault("DXGI 聚合續行重播時應取回結果");});
    {
        const auto create_source_loader=[this](GuestState& s,GuestMemory& m,const WindowsServiceDescriptor& api,
            bool file,bool resource,std::uint64_t source,std::uint64_t second,std::uint64_t destination){
            const std::string version=api.symbol.starts_with("D3DX10")?"D3DX10":"D3DX11";
            const bool wide=api.symbol.ends_with('W');
            const std::string name=version+(file?(wide?"CreateAsyncFileLoaderW":"CreateAsyncFileLoaderA"):
                resource?(wide?"CreateAsyncResourceLoaderW":"CreateAsyncResourceLoaderA"):"CreateAsyncMemoryLoader");
            return static_cast<std::uint32_t>(file?
                nested_service(s,m,api.family,name,{source,destination}):
                nested_service(s,m,api.family,name,{source,second,destination}));
        };
        {
#include "d3dx_texture_pump_dispatch.inc"
        }
#include "d3dx_shader_pump_dispatch.inc"
    }
    if(service.symbol=="D3DWriteBlobToFile"){
        return nested_continuation(state,memory,"寫入著色器 Blob",[this,service](GuestState& s,GuestMemory& m)->service_callback::Task<std::optional<std::uint32_t>>{
            const WindowsCall arg(s,m,service);
            const auto finish=[&](std::uint32_t hr){arg.return_to(s,hr);return std::optional<std::uint32_t>{};};
            const auto object=arg(0);
            if(!object || !arg(1))co_return finish(0x80070057U);
            const auto file=nested_service(s,m,"kernel32.dll","CreateFileW",{arg(1),0x40000000U,1,0,arg(2)?2U:1U,0x80,0});
            if(file==(x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX))co_return finish(0x80070000U|last_error_);
            const auto unit=x86_?4U:8U;
            const auto bits=static_cast<std::uint8_t>(unit*8);
            std::uint64_t written=0;
            std::uint32_t hr=0;
            try{
                const auto table=m.load(GuestAddress{object},bits);
                const auto word_mask=x86_?std::uint64_t{UINT32_MAX}:UINT64_MAX;
                const auto size=(co_await service_callback::call_value(m.load(GuestAddress{table+4*unit},bits),{object}))&word_mask;
                const auto data=(co_await service_callback::call_value(m.load(GuestAddress{table+3*unit},bits),{object}))&word_mask;
                written=allocate_heap(m,4);
                if(!written)hr=0x8007000eU;
                else if(size>UINT32_MAX || !nested_service(s,m,"kernel32.dll","WriteFile",{file,data,size,written,0}) ||
                        m.load(GuestAddress{written},32)!=size)hr=0x80004005U;
            }catch(const MemoryFault&){hr=0x80070057U;}
            catch(const std::bad_alloc&){hr=0x8007000eU;}
            if(written)(void)free_heap(m,written,s);
            (void)nested_service(s,m,"kernel32.dll","CloseHandle",{file});
            co_return finish(hr);
        });
    }
    // 診斷：X64ARM_TRACE_D3D11_FULL=1 統計走完整路徑（非本地）的 D3D11 呼叫：服務、呼叫執行緒、是否串流擁有者、是否串流的立即內容、
    // 串流是否有擁有者、Map 類型；含排空的整體耗時，每 2 秒輸出一次。
    static const bool trace_full=std::getenv("X64ARM_TRACE_D3D11_FULL")!=nullptr;
    struct FullTrace {std::uint64_t start{};std::string key;
        ~FullTrace(){
            if(!start)return;
            static std::mutex lock;static std::map<std::string,std::pair<std::uint64_t,std::uint64_t>> totals;static std::uint64_t next=0;
            const auto now=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);const std::lock_guard guard(lock);
            auto& entry=totals[key];++entry.first;entry.second+=now-start;
            if(now>=next){
                if(next){
                    std::vector<std::pair<std::uint64_t,std::string>> rows;for(const auto& [k,v]:totals)rows.emplace_back(v.second,k+" n="+std::to_string(v.first));
                    std::sort(rows.rbegin(),rows.rend());
                    for(std::size_t i=0;i<std::min<std::size_t>(rows.size(),12);++i)std::fprintf(stderr,"[d3d11_full] %.2f ms %s\n",static_cast<double>(rows[i].first)/1e6,rows[i].second.c_str());
                }
                totals.clear();next=now+UINT64_C(2000000000);
            }
        }} full_trace{};
    if(trace_full && d3d11_stream_ && !graphics_local() && service.family=="internal-d3d11"){
        const auto& stream=*d3d11_stream_;
        const auto owner=stream.owner.load(std::memory_order_relaxed),context=stream.context.load(std::memory_order_relaxed);
        std::string key=std::string(service.symbol)+" tid="+std::to_string(resident_context_key(state))+(owner?(state.gs_base==owner?" owner":" other"):" no-owner")+
            (context && state.reg(Gpr::Rcx)==context?" immediate":" ctx?");
        if(service.symbol=="Map")key+=" type="+std::to_string(static_cast<std::uint32_t>(state.reg(Gpr::R9)));
        // 協調者本地完成的呼叫另標記；CreateBuffer 附上用途、綁定、CPU 存取、大小級距與是否有初始資料，用來判斷能否改由 worker 完成。
        if(graphics_coordinator_local())key+=" local";
        if(service.symbol=="Map" && d3d11_){
            const auto resource=d3d11_->objects.find_fast(state.reg(Gpr::Rdx));
            if(resource!=d3d11_->objects.end() && resource->second.identity){
                const auto& id=*resource->second.identity;
                key+=id.kind==Kind::BufferObject?" buffer":" texture";
                key+=id.persistent_maps.contains(static_cast<std::uint32_t>(state.reg(Gpr::R8)))?" kept":" first";
            }
        }
        if(service.symbol=="CreateBuffer")try{
            const auto desc=state.reg(Gpr::Rdx);
            const auto width=static_cast<std::uint32_t>(memory.load(GuestAddress{desc},32));
            char flags[48];std::snprintf(flags,sizeof flags," bind=0x%x cpu=0x%x",static_cast<unsigned>(memory.load(GuestAddress{desc+8},32)),
                static_cast<unsigned>(memory.load(GuestAddress{desc+12},32)));
            key+=" usage="+std::to_string(static_cast<std::uint32_t>(memory.load(GuestAddress{desc+4},32)))+flags+" size<=2^"+
                 std::to_string(width>1?std::bit_width(width-1):0)+(state.reg(Gpr::R8)?" init":"");
        }catch(...){}
        key+=std::string(" refusal=")+(d3d11_local_refusal?d3d11_local_refusal:"none")+" deferred="+std::to_string(d3d11_?d3d11_->deferred_releases.size()/64*64:0);
        full_trace.key=std::move(key);full_trace.start=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    }
    // 全停中交給協調者的擁有者呼叫：能排入命令環的由協調者代為排入（見 d3d11_stream_full_enqueue），不排空佇列。
    if(d3d11_stream_ && !graphics_local() && !graphics_coordinator_local() &&
       !dxgi_guest_layers() && d3d11_stream_full_enqueue(state,memory,service))return std::nullopt;
    // 完整服務要看到佇列裡所有命令的結果（worker、協調者本地與串流執行緒自己都是本地路徑，各有處理）；擁有者自己的 Map／Unmap 只等同一資源。
    if(d3d11_stream_ && !graphics_local() && !d3d11_stream_owner_resource_sync(state,memory,service))d3d11_stream_full_service_sync(service);
#include "d3d_creation_exports.inc"
#include "d3d_layer_creation.inc"
    if(front_path && symbol=="Map" && graphics_local() && d3d11_ && service.family=="internal-d3d11" &&
       runtime_.network.external_io && !dxgi_guest_layers()){
        static const bool enabled=[] {const auto* value=std::getenv("X64ARM_D3D11_APPEND_MAP");return !value || std::string_view(value)!="0";}();
        const WindowsCall arg(state,memory,service);
        if(enabled && d3d11_append_map(*d3d11_,memory,arg,x86_)){arg.return_to(state,0);return std::nullopt;}
    }
    if(!front_tried && front_call())return std::nullopt;
    const bool com=symbol=="AddRef" || symbol=="Release";
    const bool texture_desc=resource_queries_enabled() && (symbol=="TextureGetDesc" || symbol=="Texture2DGetDesc1");
    const bool desc=!com && (texture_desc || symbol=="BufferGetDesc" || symbol=="Texture1DGetDesc" || symbol=="Texture3DGetDesc" || symbol=="GraphicsGetDesc");
    static const bool query_front=[] {const auto* value=std::getenv("X64ARM_D3D11_QUERY_FRONT_PATH");return !value || std::string_view(value)!="0";}();
    const bool query_call=query_front && (symbol=="GetData" || symbol=="GetDataSize");
    if(front_path && (com || desc || query_call) && d3d11_ &&
       (service.family=="internal-d3d11" || (com && service.family=="internal-d3d10"))){
        std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
        auto& bridge=*d3d11_;
        if(runtime_.network.external_io && (graphics_local() || bridge.deferred_releases.empty())){
            const WindowsCall arg(state,memory,service);
            if(const auto found=bridge.objects.find_fast(arg(0));found!=bridge.objects.end() && found->second.identity){
                auto& id=*found->second.identity;
                if(symbol=="AddRef"){
                    if(const auto count=adjust_references(memory,id,true)){arg.return_to(state,*count);return std::nullopt;}
                }else if(symbol=="Release"){
                    if(const auto count=adjust_references(memory,id,false,1)){arg.return_to(state,*count);return std::nullopt;}
                }else{
                    const auto device=id.device?bridge.objects.find_fast(id.device):found;
                    if(device!=bridge.objects.end() && device->second.identity &&
                       !(device->second.identity->protected_threads && device->second.identity->lock_address)){
                        if(desc && (!texture_desc || found->second.kind==Kind::Texture)){
                            if(texture_desc)write_texture_desc(memory,id,arg(1),symbol=="Texture2DGetDesc1");
                            else memory.write(GuestAddress{arg(1)},id.desc);
                            arg.return_to(state,0);return std::nullopt;
                        }
                        // 佇列順序已由串流入口處理。需補建延遲內容或處理先前例外時交回完整派送。
                        if(!d3d11_front_exception && (graphics_local() || bridge.record_pending.empty())){
                            if(symbol=="GetDataSize" && id.query_size){
                                arg.return_to(state,id.query_size);return std::nullopt;
                            }
                            if(symbol=="GetData" && found->second.kind==Kind::Context && !id.context_type){
                                const auto item=bridge.objects.find_fast(arg(1));
                                if(item!=bridge.objects.end() && item->second.identity){
                                    const auto& query=item->second.identity;
                                    if(query->device==id.device && query->query_size && query->query_fields->query_issued && !query->query_fields->query_active){
                                        try{
                                            const auto result=d3d11_read_issued_query(memory,found->second.identity,query,word(query->desc,0),arg);
                                            arg.return_to(state,result);return std::nullopt;
                                        }catch(...){d3d11_front_exception=std::current_exception();}
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    return invoke_d3d11_full(state,memory,service);
}
std::optional<std::uint32_t> WindowsServices::invoke_d3d11_full(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    // 新包裝一開始即歸 D3D11 使用，須和再次取得時一樣先等先前的 D3D12 提交完成重播。
    if(service.symbol=="CreateWrappedResource" || service.symbol=="AcquireWrappedResources" ||
       service.symbol=="ReleaseWrappedResources")d3d12_drain();
    // worker 可直接執行裝置內容方法（見 graphics_worker_service）；所有 D3D11 服務在此串行化。
    // 以登記等待者的方式取鎖：D3D12 提交執行緒看到等待者就在命令之間讓出（DXGI EnumOutputs／GetDesc 原本在全停中等整段重播）。
    std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
    if(!runtime_.network.external_io)throw HostCallFault("原生硬體裝置不能在 compare 模式建立或使用");
    if(!d3d11_)d3d11_=std::make_shared<D3D11State>();
    auto& bridge=*d3d11_;
    const WindowsCall original_arg(state,memory,service);auto symbol=service.symbol;std::string adapted_symbol;
    std::array<std::uint64_t,20> adapted_arguments{};std::uint32_t adapted_mask=0;
    const auto arg=[&](unsigned i){return i<20 && (adapted_mask&(1U<<i))?adapted_arguments[i]:original_arg(i);};
    const auto adapt=[&](unsigned i,std::uint64_t value){adapted_arguments.at(i)=value;adapted_mask|=1U<<i;};
    std::vector<std::uint64_t> temporary_arguments;std::function<void()> finish_adapter;std::optional<float> float_result;
    bool effect_compile=false,effect_compile_pool=false;
    unsigned effect_device_arg=0,effect_output_arg=0;
    std::uint64_t effect_code_slot=0,compile_status=0;
    struct TemporaryCleanup {
        WindowsServices& self;GuestMemory& memory;const GuestState& state;const std::vector<std::uint64_t>& pointers;
        ~TemporaryCleanup(){for(auto pointer:pointers)(void)self.free_heap(memory,pointer,state);}
    } temporary_cleanup{*this,memory,state,temporary_arguments};
    const unsigned pointer_size=x86_?4:8;const std::uint8_t pointer_bits=x86_?32:64;
    const auto u32=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};
    const auto output=[&](unsigned i){memory.check(GuestAddress{arg(i)},pointer_size,Access::Write);};
    const auto object=[&](std::uint64_t address)->Object& {
        const auto found=bridge.objects.find_fast(address);if(found==bridge.objects.end()){bridge.dump_lifetime(address);throw HostCallFault("D3D11 COM 物件已釋放或位址無效");}return found->second;
    };
    const auto typed=[&](std::uint64_t address,Kind kind)->std::shared_ptr<Identity> {
        auto& value=object(address);if(value.kind!=kind)throw HostCallFault("D3D11 COM 介面類型不符");return value.identity;
    };
    const auto hold=[&](std::uint64_t address) {
        const auto count=adjust_references(memory,*object(address).identity,true);if(!count)throw HostCallFault("D3D11 reference count 溢位");return *count;
    };
    const auto retain=[&](std::uint64_t address) {
        auto& count=object(address).identity->internal_references;
        if(count==UINT32_MAX)throw HostCallFault("D3D11 內部引用計數溢位");
        ++count;
    };
    const auto internal_binding=[](const Identity& owner,std::string_view name) {
        return owner.kind==Kind::Context || owner.kind==Kind::ContextState || (owner.kind==Kind::SwapChain && (name=="Backbuffers" || name=="PresentResolve"));
    };
#include "graphics_fullscreen_window.inc"
    const auto restore_fullscreen=[&](const std::shared_ptr<Identity>& id){
        if(!id->swap_fields->fullscreen)return true;
        if(!restore_graphics_fullscreen(*id))return false;
        put_word(id->desc,x86_?48:56,1);return true;
    };
    static const bool slot_reuse=[] {const auto* value=std::getenv("X64ARM_D3D11_SLOT_REUSE");return !value || std::string_view(value)!="0";}();
    // 持久映射區塊依大小保留（見 D3D11State::map_blocks）；不符合條件時由呼叫者照常 free_heap。
    const auto keep_block=[&](std::uint64_t pointer,std::size_t size)->bool {
        if(!d3d11_map_block_reuse_enabled() || !size || size>(std::size_t{4}<<20) || bridge.map_block_bytes+size>(std::size_t{64}<<20))return false;
        const auto live=allocations_.find(pointer);if(live==allocations_.end() || live->second!=d3d11_block_logical(size))return false;
        auto& list=bridge.map_blocks[size];if(list.size()>=512)return false;
        bridge.note('K',pointer,size,graphics_local(),x86_?state.fs_base:state.gs_base);list.push_back(pointer);bridge.map_block_bytes+=size;return true;
    };
    // DISCARD 免複製更名的配對（見 D3D11DiscardAliasPool）：先取現成的；沒有而且不在 worker／串流執行緒上時由這裡建立（一次數個，
    // 之後 worker 直接取用）：宿主分頁映入客體，並建立以同一段記憶體為內容的別名緩衝。取不到回 false，呼叫端走複製路徑。
    const auto take_alias_pair=[&](const std::shared_ptr<NativeOpenGlContext>& native,std::size_t width,D3D11DiscardAliasPool::Pair& pair)->bool {
        auto& pool=*bridge.discard_aliases;
        if(pool.take(width,native,pair))return true;
        if(graphics_local())return false;
        const auto size=D3D11DiscardAliasPool::rounded(width);const auto limit=d3d11_discard_alias_limit(x86_);
        const auto reserve=[&]{const std::lock_guard lock(pool.mutex);if(pool.bytes+size>limit)return false;pool.bytes+=size;return true;};
        bool reclaimed=false;
        pool.track(native);
        for(int created=0;created<4;++created){
            bool reserved=reserve();
            if(!reserved && !reclaimed){
                // 總量不足時先回收已銷毀後端留下的閒置配對（只有協調者能解除客體映射）。
                reclaimed=true;
                const auto stale=pool.expired();
                for(const auto& item:stale){try{memory.unmap(GuestAddress{item.address},item.size);}catch(const std::exception&){}}
                if(!stale.empty() && d3d11_discard_alias_trace())std::fprintf(stderr,"[d3d11_alias] reclaimed=%zu\n",stale.size());
                reserved=reserve();
            }
            if(!reserved){pool.full.store(true,std::memory_order_relaxed);break;}
            const auto undo=[&]{const std::lock_guard lock(pool.mutex);pool.bytes-=size;pool.full.store(true,std::memory_order_relaxed);};
            auto pages=detail::host_anonymous_pages(size);if(!pages){undo();break;}
            const std::span<std::uint8_t> bytes(static_cast<std::uint8_t*>(pages.get()),size);
            const auto address=map_host_memory(memory,pages,bytes);if(!address){undo();break;}
            auto alias=native->graphics_buffer_alias(pages,bytes);
            if(!alias){try{memory.unmap(GuestAddress{address},size);}catch(const std::exception&){}undo();break;}
            pool.put(D3D11DiscardAliasPool::Pair{address,size,std::move(alias),native,native.get(),bytes.data()});pool.created.fetch_add(1,std::memory_order_relaxed);
        }
        return pool.take(width,native,pair);
    };
    // 遞迴釋放不經 std::function：其捕獲超過小物件緩衝，原本每個 D3D11 呼叫都多一次堆積配置。
    const auto on12_reference=[&](std::uint64_t address,bool retain){
        GuestState nested=state;
        nested.reg(Gpr::Rcx)=address;
        invoke_d3d12(nested,memory,WindowsServiceDescriptor{"internal-d3d12",retain?"Interop.AddRef":"Interop.Release",1});
    };
    struct LayerRelease {std::uint64_t outer,inner,storage;bool internal;};
    std::vector<LayerRelease> layer_releases;
    std::optional<GuestCallback> layer_query;
    const auto release_object=[&](const auto& self,std::uint64_t address,bool internal=false,bool guest_release=false)->std::uint32_t {
        auto id=object(address).identity;const auto references=reference_count(memory,*id);
        if(!(internal?id->internal_references:references)){
            // 多個客體包裝物件可能共用同一個資源指標，卻各自呼叫 Release。
            // 僅在實際檢視仍持有這個資源時拒絕多出的公開釋放。不可扣除檢視的
            // 內部引用，後續 GetResource 仍須可重新取得；引擎本身的錯配照常中止。
            static const bool strict=std::getenv("X64ARM_D3D11_STRICT_RELEASE")!=nullptr;
            if(guest_release && !internal && !strict && !id->api10 && id->internal_references && resource_kind(id->kind) &&
               std::any_of(bridge.objects.begin(),bridge.objects.end(),[&](const auto& entry){
                   const auto& owner=entry.second.identity;
                   return owner && owner->internal_texture && owner->texture==address && graphics_view_kind(owner->kind);
               })){
                ++bridge.rejected_view_releases;
                if(bridge.rejected_view_releases==1 || bridge.lifetime_trace())
                    std::fprintf(stderr,"[d3d11_release] rejected duplicate resource=0x%llx public_refs=0 internal_refs=%u\n",
                        static_cast<unsigned long long>(address),id->internal_references);
                return references;
            }
            bridge.dump_lifetime(address);
            std::fprintf(stderr,"[d3d11_release] address=0x%llx root=0x%llx kind=%u internal=%u public_refs=%u internal_refs=%u deferred=%zu\n",
                static_cast<unsigned long long>(address),static_cast<unsigned long long>(id->root),
                static_cast<unsigned>(id->kind),static_cast<unsigned>(internal),static_cast<unsigned>(references),
                static_cast<unsigned>(id->internal_references),bridge.deferred_releases.size());
            throw HostCallFault("D3D11 物件引用計數已為零");
        }
        const bool last=references==(internal?0U:1U) && id->internal_references==(internal?1U:0U);
        if(graphics_local() && last){bridge.note('D',address,internal,true,x86_?state.fs_base:state.gs_base);bridge.deferred_releases.emplace_back(address,internal);return 0;}
        if(last && id->swap_fields.peek().fullscreen && !restore_fullscreen(id))throw WindowPresentationFault("無法恢復 DXGI 全螢幕視窗");
        if(last && id->lock_address && runtime_.critical_sections.at(id->lock_address).owner)throw HostCallFault("不可釋放仍鎖定的 D3D11 裝置");
        if(last && id->swap_fields.peek().dxgi_layer){
            // 聚合的內層先執行自己的 Release，外層及工作儲存維持到回呼完成。
            layer_releases.push_back({address,id->swap_fields.peek().dxgi_layer,id->swap_fields.peek().dxgi_layer_storage,internal});
            id->swap_fields->dxgi_layer=id->swap_fields->dxgi_layer_storage=0;
            return 0;
        }
        // 以原子遞減觀察到的值回覆，避免再查表或從先前讀到的數值推算。
        auto remaining=references;
        if(internal)--id->internal_references;
        else if(const auto count=adjust_references(memory,*id,false))remaining=*count;
        else throw HostCallFault("D3D11 COM 物件引用計數已為零");
        if(id->internal_references || remaining || reference_count(memory,*id))return remaining;
        if(id->kind==Kind::Context && !id->context_type && id->device){
            auto& slot=object(id->device).identity->immediate_context;
            if(slot==id->root)slot=0;
        }
        for(auto ref=id->swap_fields.peek().on12_refs.rbegin();ref!=id->swap_fields.peek().on12_refs.rend();++ref)on12_reference(*ref,false);
        ++bridge.destroyed_objects;
        if(d3d11_stream_ && !id->persistent_maps.empty()){const std::lock_guard lock(d3d11_stream_->front_dropped_mutex);d3d11_stream_->front_dropped.push_back(address);d3d11_stream_->front_epoch.fetch_add(1,std::memory_order_release);}
        // 位址可能被新物件重用，命令串流不得再認得這個內容（協調者本地路徑的銷毀不經全停）。
        if(id->kind==Kind::Context && d3d11_stream_)d3d11_stream_->context.store(0,std::memory_order_relaxed);
        if(id->kind==Kind::Context && id->context_type){
            d3d11_deferred_contexts().remove(id->root);d3d11_deferred_contexts().remove(address);
            // 次要命令環歸還給下一個延遲內容（銷毀只在協調者的同步點之後，環已清空）。
            if(id->context_fields.peek().record_stream){
                auto& table=d3d11_deferred_streams();
                for(std::size_t i=0;i<table.capacity;++i)if(table.items[i].load(std::memory_order_relaxed)==id->context_fields.peek().record_stream)table.contexts[i].store(0,std::memory_order_release);
                id->context_fields.peek().record_stream->context.store(0,std::memory_order_relaxed);id->context_fields.peek().record_stream->owner.store(0,std::memory_order_relaxed);
                id->context_fields.peek().record_stream->side_pending.store(0,std::memory_order_relaxed);id->context_fields->record_stream=nullptr;
            }
        }
        // 位址也可能變成別的緩衝：可排入更新的緩衝要重新核對。
        if(d3d11_stream_)d3d11_stream_->update_epoch.fetch_add(1,std::memory_order_release);
        // 裝置銷毀時輸出 Metal 後端統計（draws、encoders、GPU 忙碌時間、CPU 等待），供 CPU／GPU 瓶頸判斷。
        if(id->kind==Kind::Device && id->native && !id->api10)
            std::fprintf(stderr,"[d3d11_metal] device=0x%llx frames=%llu %s\n",static_cast<unsigned long long>(id->root),
                static_cast<unsigned long long>(bridge.graphics_frames),id->native->statistics().c_str());
        if(id->kind==Kind::Device && (std::getenv("X64ARM_TRACE_D3D11_STREAM") || std::getenv("X64ARM_TRACE_D3D11_DEFERRED_STREAM"))){
            d3d11_stream_trace();
            std::fprintf(stderr,"[d3d11_map] append_hits=%llu\n",static_cast<unsigned long long>(bridge.append_map_hits));
        }
        if(id->kind==Kind::Device && std::getenv("X64ARM_TRACE_D3D11_WORKER_CREATE"))
            std::fprintf(stderr,"[d3d11_worker_create] textures=%llu staging_first_maps=%llu textures_active=%d staging_maps_active=%d\n",
                static_cast<unsigned long long>(bridge.worker_texture_creations),static_cast<unsigned long long>(bridge.worker_staging_maps),
                bridge.worker_texture_creations?1:0,bridge.worker_staging_maps?1:0);
        // 命令執行緒可能仍以參照讀取此 context 的繪製狀態快取。
        if(id->pipeline && std::any_of(id->pipeline->draw_caches.begin(),id->pipeline->draw_caches.end(),[](const auto& cache){return bool(cache);}) && id->native)id->native->graphics_sync();
        // D3D10 的管線綁定不增加 COM 引用；物件銷毀時自動清除所有綁定位置。
        if(id->api10)for(auto& [pointer,entry]:bridge.objects){
            auto& context=*entry.identity;if(pointer!=context.root || !context.weak_bindings)continue;
            for(auto& [name,values]:context.bindings){(void)name;for(auto& bound:values)
                if(bound && std::any_of(id->interfaces.begin(),id->interfaces.end(),[&](const auto& item){return item.second==bound;}))bound=0;}
        }
        if(!id->weak_bindings)for(auto& [name,values]:id->bindings){for(auto pointer:values)if(pointer)self(self,pointer,internal_binding(*id,name));}
        if(id->context_fields.peek().active_state)self(self,id->context_fields.peek().active_state);
        if(id->effect_fields.peek().sprite_state)for(const auto& item:id->effect_fields.peek().sprite_state->items)if(item.retained)self(self,item.texture);
        for(auto& [guid,pointer]:id->private_interfaces){(void)guid;if(pointer)self(self,pointer);}
        if(id->effect_fields.peek().font_state && id->effect_fields.peek().font_state->dc){const auto found=gui_.contexts.find(id->effect_fields.peek().font_state->dc);if(found!=gui_.contexts.end()){const auto bitmap=found->second.bitmap;rasters_.erase(bitmap);gui_.bitmaps.erase(bitmap);erase_gui_dc(id->effect_fields.peek().font_state->dc);}gui_.fonts.erase(id->effect_fields.peek().font_state->handle);}
        if(id->effect_fields.peek().sprite_state && id->effect_fields.peek().sprite_state->saved)for(const auto& [key,values]:id->effect_fields.peek().sprite_state->saved->bindings){(void)key;for(auto pointer:values)if(pointer)self(self,pointer);}
        if(id->factory)self(self,id->factory);
        if(id->adapter)self(self,id->adapter);
        if(id->swap_fields.peek().fullscreen_output)self(self,id->swap_fields.peek().fullscreen_output);
        if(id->lock_address)runtime_.critical_sections.erase(id->lock_address);
        for(const auto& [kind,pointer]:id->interfaces){bridge.note('X',pointer,static_cast<std::uint64_t>(kind),graphics_local(),x86_?state.fs_base:state.gs_base);bridge.objects.erase(pointer);}
        for(const auto pointer:id->allocations){
            // 持久映射區塊留給下一次同大小的第一次對應。要先於下面的介面槽回收：16 bytes 以下的映射區塊（16 bytes 的常數緩衝、4×4 的
            // 壓縮貼圖）配置大小同為 16，原本全被當成介面槽收走，同大小的第一次對應因此每次都要回協調者配置。
            if(const auto kept=std::find_if(id->persistent_maps.begin(),id->persistent_maps.end(),[&](const auto& item){return item.second.pointer==pointer;});
               kept!=id->persistent_maps.end() && keep_block(pointer,kept->second.size))continue;
            // 16 bytes 的存活區塊（介面物件、引用計數格）留給下一個介面重用；其他配置與被客體破壞的區塊照常處理。
            if(slot_reuse && bridge.free_slots.size()<4096){
                const auto live=allocations_.find(pointer);
                if(live!=allocations_.end() && live->second==16){bridge.note('F',pointer,0,graphics_local(),x86_?state.fs_base:state.gs_base);bridge.free_slots.push_back(pointer);continue;}
            }
            if(!free_heap(memory,pointer,state))throw HostCallFault("D3D11 物件配置已被客體破壞");
        }
        if(bridge.objects.empty() && !bridge.free_slots.empty()){auto slots=std::move(bridge.free_slots);bridge.free_slots.clear();for(const auto slot:slots)(void)free_heap(memory,slot,state);}
        if(bridge.objects.empty() && !bridge.map_blocks.empty()){
            auto blocks=std::move(bridge.map_blocks);bridge.map_blocks.clear();bridge.map_block_bytes=0;
            for(const auto& [size,list]:blocks){(void)size;for(const auto block:list)(void)free_heap(memory,block,state);}
        }
        if(id->current_view)self(self,id->current_view,true);
        if(id->texture)self(self,id->texture,id->internal_texture);
        if(id->api10 && id->immediate_context){auto context=object(id->immediate_context).identity;context->device=0;self(self,id->immediate_context);}
        if(id->device)self(self,id->device);
        return 0;
    };
    const auto release=[&](std::uint64_t address){release_object(release_object,address);};
    const auto guest_reference=[&](){
        const auto address=arg(0);
        return symbol=="AddRef"?hold(address):release_object(release_object,address,false,true);
    };
    struct SurfaceContextReference {
        const decltype(release)& release_context;
        std::uint64_t pointer{};
        ~SurfaceContextReference(){if(pointer)release_context(pointer);}
    } surface_context{release};
    const auto release_internal=[&](std::uint64_t address){release_object(release_object,address,true);};
    const auto hold_binding=[&](const Identity& owner,std::string_view name,std::uint64_t address){
        if(internal_binding(owner,name))retain(address);else (void)hold(address);
    };
    const auto release_binding=[&](const Identity& owner,std::string_view name,std::uint64_t address){
        release_object(release_object,address,internal_binding(owner,name));
    };
    const bool guest_queries=resource_queries_enabled() && !x86_ && !dxgi_guest_layers();
    const auto vtable=[&](Kind kind,bool api10) {
        const auto key=std::pair{kind,api10};
        if(bridge.vtables.contains(key))return bridge.vtables.at(key);
        bool d10_table=false;
        std::size_t count=3;
        std::map<std::size_t,std::string_view> methods{{0,"QueryInterface"},{1,"AddRef"},{2,"Release"}};
        if(child(kind))methods.insert({{3,"GetDevice"},{4,"GetPrivateData"},{5,"SetPrivateData"},{6,"SetPrivateDataInterface"}});
        if(resource_kind(kind))methods.insert({{7,"ResourceGetType"},{8,"SetEvictionPriority"},{9,"GetEvictionPriority"}});
        switch(kind){
        case Kind::On12Device:count=6;methods.insert({{3,"CreateWrappedResource"},{4,"ReleaseWrappedResources"},{5,"AcquireWrappedResources"}});break;
        case Kind::StateBlock10:count=7;methods={{0,"QueryInterface"},{1,"AddRef"},{2,"Release"},{3,"StateBlockCapture"},{4,"StateBlockApply"},{5,"StateBlockReleaseObjects"},{6,"GetDevice"}};break;
        case Kind::Blob:count=5;methods.insert({{3,"BlobPointer"},{4,"BlobSize"}});break;
        // ID3DX10／ID3DX11DataLoader 不是 COM 介面：只有 Load、Decompress、Destroy 三個方法。
        case Kind::DataLoader:count=3;methods={{0,"DataLoaderLoad"},{1,"DataLoaderDecompress"},{2,"DataLoaderDestroy"}};break;
        case Kind::DataProcessor:count=3;methods={{0,"DataProcessorProcess"},{1,"DataProcessorCreateDeviceObject"},{2,"DataProcessorDestroy"}};break;
#include "d3d11_graphics_vtables.inc"
#include "d3d10_effect_vtables.inc"
#include "d3d10_sprite_vtables.inc"
#include "d3d10_mesh_vtables.inc"
#include "d3d11_reflection_vtables.inc"
        case Kind::VideoDevice:count=20;methods.insert({{3,"CreateVideoDecoder"},{4,"CreateVideoProcessor"},{7,"CreateVideoDecoderOutputView"},{8,"CreateVideoProcessorInputView"},{9,"CreateVideoProcessorOutputView"},{10,"CreateVideoProcessorEnumerator"},{11,"GetVideoDecoderProfileCount"},{12,"GetVideoDecoderProfile"},{13,"CheckVideoDecoderFormat"},{14,"GetVideoDecoderConfigCount"},{15,"GetVideoDecoderConfig"}});break;
        case Kind::VideoContext:count=65;methods.insert({{7,"GetDecoderBuffer"},{8,"ReleaseDecoderBuffer"},{9,"DecoderBeginFrame"},{10,"DecoderEndFrame"},{11,"SubmitDecoderBuffers"}});
            // 13～53 與 63、64：影片處理器的輸出／串流狀態與 Blt（順序即 ID3D11VideoContext 的宣告順序）。
            {
                static constexpr std::array<std::string_view,41> names{
                    "VideoProcessorSetOutputTargetRect","VideoProcessorSetOutputBackgroundColor","VideoProcessorSetOutputColorSpace","VideoProcessorSetOutputAlphaFillMode",
                    "VideoProcessorSetOutputConstriction","VideoProcessorSetOutputStereoMode","VideoProcessorSetOutputExtension",
                    "VideoProcessorGetOutputTargetRect","VideoProcessorGetOutputBackgroundColor","VideoProcessorGetOutputColorSpace","VideoProcessorGetOutputAlphaFillMode",
                    "VideoProcessorGetOutputConstriction","VideoProcessorGetOutputStereoMode","VideoProcessorGetOutputExtension",
                    "VideoProcessorSetStreamFrameFormat","VideoProcessorSetStreamColorSpace","VideoProcessorSetStreamOutputRate","VideoProcessorSetStreamSourceRect",
                    "VideoProcessorSetStreamDestRect","VideoProcessorSetStreamAlpha","VideoProcessorSetStreamPalette","VideoProcessorSetStreamPixelAspectRatio",
                    "VideoProcessorSetStreamLumaKey","VideoProcessorSetStreamStereoFormat","VideoProcessorSetStreamAutoProcessingMode","VideoProcessorSetStreamFilter",
                    "VideoProcessorSetStreamExtension",
                    "VideoProcessorGetStreamFrameFormat","VideoProcessorGetStreamColorSpace","VideoProcessorGetStreamOutputRate","VideoProcessorGetStreamSourceRect",
                    "VideoProcessorGetStreamDestRect","VideoProcessorGetStreamAlpha","VideoProcessorGetStreamPalette","VideoProcessorGetStreamPixelAspectRatio",
                    "VideoProcessorGetStreamLumaKey","VideoProcessorGetStreamStereoFormat","VideoProcessorGetStreamAutoProcessingMode","VideoProcessorGetStreamFilter",
                    "VideoProcessorGetStreamExtension","VideoProcessorBlt"};
                for(std::size_t i=0;i<names.size();++i)methods.emplace(13+i,names[i]);
                methods.insert({{63,"VideoProcessorSetStreamRotation"},{64,"VideoProcessorGetStreamRotation"}});
            }
            break;
        case Kind::VideoEnumerator:count=13;methods.insert({{7,"GetVideoProcessorContentDesc"},{8,"CheckVideoProcessorFormat"},{9,"GetVideoProcessorCaps"},{10,"GetVideoProcessorRateConversionCaps"},{11,"GetVideoProcessorCustomRate"},{12,"GetVideoProcessorFilterRange"}});break;
        case Kind::VideoProcessor:count=9;methods.insert({{7,"VideoProcessorGetContentDesc"},{8,"VideoProcessorGetRateConversionCaps"}});break;
        case Kind::Texture:count=12;methods.insert({{7,"ResourceGetType"},{10,"TextureGetDesc"},{11,"Texture2DGetDesc1"}});break;
        case Kind::Fence:count=10;methods.insert({{7,"FenceCreateSharedHandle"},{8,"FenceGetCompletedValue"},{9,"FenceSetEventOnCompletion"}});break;
        case Kind::Annotation:count=7;methods.insert({{3,"AnnotationBeginEvent"},{4,"AnnotationEndEvent"},{5,"AnnotationSetMarker"},{6,"AnnotationGetStatus"}});break;
        case Kind::Decoder:count=9;methods[7]="GetCreationParameters";break;
        case Kind::View:count=9;methods.insert({{7,"ViewGetResource"},{8,"ViewGetDesc"}});break;
        case Kind::Multithread:count=7;methods.insert({{3,"Enter"},{4,"Leave"},{5,"SetMultithreadProtected"},{6,"GetMultithreadProtected"}});break;
        }
        #include "d3d10_vtables.inc"
        // vtable 前一格保存同家族的 Release 服務，供客體 Release 常式在最後一次（或計數異常）時尾跳。
        // x64 的 AddRef／Release 槽指向客體常式，不離開原生碼；X64ARM_D3D11_GUEST_REFCOUNT=0 維持服務。
        static const bool guest_refcount=[] {const auto* value=std::getenv("X64ARM_D3D11_GUEST_REFCOUNT");return !value || std::string_view(value)!="0";}();
        const auto family=d10_table?"internal-d3d10":"internal-d3d11";
        const auto base=runtime_allocate(memory,{},(count+1)*pointer_size),pointer=base+pointer_size;
        memory.store(GuestAddress{base},pointer_bits,resolve(family,"Release").value);
        const bool com=methods.contains(1) && methods.contains(2) && methods.at(1)=="AddRef" && methods.at(2)=="Release";
        const auto add_ref=guest_refcount && com?guest_thread_routine("ComBridgeAddRef"):GuestAddress{0};
        const auto release_ref=guest_refcount && com?guest_thread_routine("ComBridgeRelease"):GuestAddress{0};
        std::vector<std::uint64_t> targets(count);
        for(std::size_t i=0;i<count;++i){
            auto& target=targets[i];target=resolve(family,methods.contains(i)?methods.at(i):"Unsupported").value;
            if(i==1 && add_ref.value && release_ref.value)target=add_ref.value;
            if(i==2 && add_ref.value && release_ref.value)target=release_ref.value;
            if(guest_queries && !api10 && !d10_table && add_ref.value && release_ref.value &&
               ((i==10 && kind==Kind::BufferObject) || (i==7 && graphics_view_kind(kind)))){
                const auto routine=guest_thread_routine(i==10?"D3D11BufferGetDesc":"D3D11GetResource");
                if(routine.value)target=routine.value;
            }
        }
        // DXGI 介面與裝置的方法由所屬 DLL 提供入口，供覆蓋層一類的函式攔截使用。D3D10 裝置兼具繪製方法，只換 IUnknown 三項，
        // 不讓每次繪製多一段跳躍。worker 與串流執行緒不載入模組，沿用原入口。
        if(!graphics_local()){
            const bool dxgi=kind==Kind::SwapChain || kind==Kind::Factory || kind==Kind::Output || kind==Kind::Adapter ||
                kind==Kind::DxgiDevice || kind==Kind::DxgiResource || kind==Kind::DxgiSurface;
            if(dxgi)publish_method_entries(state,memory,"dxgi.dll",targets);
            else if(kind==Kind::Device)publish_method_entries(state,memory,"d3d11.dll",std::span(targets).first(d10_table?3:count));
        }
        for(std::size_t i=0;i<count;++i)memory.store(GuestAddress{pointer+i*pointer_size},pointer_bits,targets[i]);
        bridge.vtables.emplace(key,pointer);return pointer;
    };
    // 16 bytes 的客體區塊：先取回收槽（清零後與新配置相同），沒有才配置；槽所在頁被客體改過保護時放棄該槽。
    // worker 與串流執行緒（graphics_local）不配置或釋放 heap：只取預備的槽（d3d11_local_eligible 已核對數量與頁面），不足即失敗。
    const auto take_slot=[&]()->std::uint64_t {
        while(!bridge.free_slots.empty()){
            const auto address=bridge.free_slots.back();bridge.free_slots.pop_back();
            static constexpr std::array<std::uint8_t,16> zero{};
            try{memory.write(GuestAddress{address},std::span<const std::uint8_t>(zero));bridge.note('T',address,0,graphics_local(),x86_?state.fs_base:state.gs_base);return address;}
            catch(const MemoryFault&){if(graphics_local())throw;(void)free_heap(memory,address,state);}
        }
        if(graphics_local())throw std::bad_alloc{};
        return allocate_heap(memory,16);
    };
    const auto return_slot=[&](std::uint64_t address){if(graphics_local())bridge.free_slots.push_back(address);else (void)free_heap(memory,address,state);};
    const auto interface=[&](const std::shared_ptr<Identity>& id,Kind kind) {
        if(id->interfaces.contains(kind))return id->interfaces.at(kind);
        // COM 介面與紋理 array slice 的數量限制無關；配置由客體 heap、
        // 宿主配置及實際 GPU reservation 決定，不能用全域物件數誤報 OOM。
        id->allocations.reserve(id->allocations.size()+1);
        if(!id->counter){
            // 身分共用的引用計數格（見 reference_count），初值 1；列入 allocations 隨身分釋放。
            id->allocations.reserve(id->allocations.size()+2);
            const auto counter=take_slot();if(!counter)throw std::bad_alloc{};
            // +4 同時清除舊槽的裝置保護旗標或相對位移。
            memory.store(GuestAddress{counter},64,1);id->counter=counter;id->allocations.push_back(counter);
        }
        // 介面物件：[vtable][引用計數格位址]。
        const auto table=vtable(kind,id->api10),pointer=take_slot();if(!pointer)throw std::bad_alloc{};
        try {
            id->interfaces.emplace(kind,pointer);const bool inserted=bridge.objects.emplace(pointer,Object{kind,id}).second;
            bridge.note(inserted?'C':'!',pointer,static_cast<std::uint64_t>(kind),graphics_local(),x86_?state.fs_base:state.gs_base);
            memory.store(GuestAddress{pointer},pointer_bits,table);memory.store(GuestAddress{pointer+pointer_size},pointer_bits,id->counter);
        } catch(...) {id->interfaces.erase(kind);bridge.objects.erase(pointer);return_slot(pointer);throw;}
        id->allocations.push_back(pointer);
        bridge.peak_interfaces=std::max(bridge.peak_interfaces,bridge.objects.size());
        return pointer;
    };
    const auto create=[&](Kind kind,std::uint64_t device=0,bool api10=false,std::shared_ptr<NativeOpenGlContext> backend={}) {
        auto id=std::make_shared<Identity>(kind);id->api10=api10 || (device && kind!=Kind::Context && object(device).identity->api10);id->root=interface(id,kind);
        if(kind==Kind::Context)d3d11_->device_contexts.store(true,std::memory_order_relaxed);
        if(!id->api10 && (kind==Kind::Layout || kind==Kind::Blend)){
            static std::atomic<std::uint64_t> serials{};
            id->pipeline_state_serial=serials.fetch_add(1,std::memory_order_relaxed)+1;
        }
        try {if(device)hold(device);}catch(...) {release(id->root);throw;}
        id->device=device;
        try{if(backend)id->native=std::move(backend);
            else if(device)id->native=object(device).identity->native;
            else if(kind==Kind::Device || kind==Kind::Factory){
                id->native=make_metal_opengl(nullptr,1,1);
                // D3D11 裝置的 Metal 編碼移到專用宿主執行緒（見 metal_command_thread.inc）；X64ARM_METAL_COMMAND_THREAD=0 關閉。
                static const bool command_thread=[] {const auto* value=std::getenv("X64ARM_METAL_COMMAND_THREAD");return !value || std::string_view(value)!="0";}();
                if(command_thread && kind==Kind::Device && !id->api10)id->native=make_metal_command_thread(std::move(id->native));
            }
        }catch(...){release(id->root);throw;}
        return id;
    };
    const auto create_immediate=[&](Identity& device){
        auto context=create(Kind::Context,device.root);
        device.immediate_context=context->root;
        return context;
    };
    const auto make_hardware_device=[&](bool api10,std::uint32_t flags,std::uint32_t level,
                                        std::uint64_t adapter,std::uint64_t factory=0) {
        if(factory) (void)typed(factory,Kind::Factory);
        if(adapter){
            const auto supplied=typed(adapter,Kind::Adapter);
            if(factory && supplied->device!=factory)throw std::invalid_argument("DXGI 介面卡所屬的工廠不符");
        }
        auto device=create(Kind::Device,0,api10);
        device->feature_level=level;
        device->creation_flags=flags;
        try {
            if(adapter){hold(adapter);device->adapter=adapter;}
            else if(factory){
                auto selected=create(Kind::Adapter,factory);
                selected->native=device->native;
                device->adapter=selected->root;
            }
            if(api10){
                auto context=create_immediate(*device);
                context->weak_bindings=true;
                // 私有 immediate context 歸裝置所有，共用資源後端與狀態。
                release(device->root);
            }
        } catch(...) {release(device->root);throw;}
        return device;
    };
    const auto feature_level=[&](std::uint64_t address,std::uint32_t count,bool api10){
        if(!address || !count || count>16)return 0U;
        for(std::uint32_t i=0;i<count;++i){
            const auto level=static_cast<std::uint32_t>(memory.load(GuestAddress{address+4*i},32));
            if(level==0xa000 || level==0xa100 || (!api10 && level==0xb000))return level;
        }
        return 0U;
    };
    std::uint64_t result=0;
    // 成功進入獨占全螢幕的視窗：Windows 的獨占全螢幕視窗必為前景，方法完成後尚未啟用時補上啟用通知。
    std::uint64_t fullscreen_activation=0;
#include "d3d11_graphics_void.inc"
    const auto trace_invalid_argument=[&]{
        if(std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS"))
            std::fprintf(stderr,"[d3d11] %.*s: %s\n",static_cast<int>(symbol.size()),symbol.data(),bridge.last_error.c_str());
    };
    try {
        if(d3d11_front_exception){const auto error=std::exchange(d3d11_front_exception,nullptr);std::rethrow_exception(error);}
        // 延遲內容的次要環還有命令沒錄完時先不處理：繫結的內部參照在錄製時才登記，等到下一個全部清空的邊界。
        if(!graphics_local() && !bridge.deferred_releases.empty() && d3d11_deferred_streams_idle()){
            auto pending=std::move(bridge.deferred_releases);bridge.deferred_releases.clear();
            for(const auto& [address,internal]:pending){bridge.note('S',address,internal,false,x86_?state.fs_base:state.gs_base);release_object(release_object,address,internal);}
        }
        // 延遲內容的次要命令環（見 d3d11_command_stream.inc 的 D3D11DeferredStreams）：只在可以改映射的路徑（協調者本地或完整服務，此時沒有
        // worker 在 D3D11 處理程式內）建立或取用閒置的環；取不到時這個內容照舊在 worker 同步錄製。
        // 診斷：X64ARM_TRACE_D3D11_DEFERRED_STREAM=1 列出掛上的結果，裝置銷毀時輸出各環的統計。
        static const bool trace_record_stream=std::getenv("X64ARM_TRACE_D3D11_DEFERRED_STREAM")!=nullptr;
        const auto attach_record_stream=[&](const std::shared_ptr<Identity>& context){
            if(!d3d11_stream_ || x86_ || graphics_local() || !d3d11_deferred_stream_enabled() || context->context_fields->record_stream)return;
            auto& table=d3d11_deferred_streams();std::size_t index=table.capacity;
            const auto count=table.count.load(std::memory_order_relaxed);
            for(std::size_t i=0;i<count && index==table.capacity;++i)if(!table.contexts[i].load(std::memory_order_relaxed))index=i;
            if(index==table.capacity && count<table.capacity){
                auto made=std::make_shared<D3D11CommandStream>();
                const auto ring=made->slots*D3D11CommandStream::slot_bytes;
                auto block=std::make_shared<std::vector<std::uint8_t>>(ring+D3D11CommandStream::arena_bytes);
                if(const auto base=map_host_memory(memory,block,std::span<std::uint8_t>(block->data(),block->size()),false)){
                    made->secondary=true;made->guest_base=base;made->host_base=block->data();
                    made->arena_base=base+ring;made->arena_host=block->data()+ring;
                    auto* const raw=made.get();
                    if(d3d11_stream_spawn(*raw,[this,&memory,raw]{d3d11_stream_loop(memory,*raw);})){
                        table.owned[count]=std::move(made);table.items[count].store(raw,std::memory_order_release);
                        table.count.store(count+1,std::memory_order_release);index=count;
                    }
                }
            }
            if(trace_record_stream)std::fprintf(stderr,"[d3d11_stream] record attach context=0x%llx slot=%zd\n",static_cast<unsigned long long>(context->root),index==table.capacity?static_cast<std::ptrdiff_t>(-1):static_cast<std::ptrdiff_t>(index));
            if(index==table.capacity)return;
            auto* const record=table.items[index].load(std::memory_order_relaxed);
            record->owner.store(0,std::memory_order_relaxed);record->context.store(context->root,std::memory_order_relaxed);
            record->shadow_valid=false;record->constant_epoch.fetch_add(1,std::memory_order_release);
            context->context_fields->record_stream=record;table.contexts[index].store(context->root,std::memory_order_release);
        };
        if(!graphics_local() && !bridge.record_pending.empty()){
            auto pending=std::move(bridge.record_pending);bridge.record_pending.clear();
            for(const auto root:pending)if(const auto found=bridge.objects.find(root);found!=bridge.objects.end() && found->second.kind==Kind::Context &&
                found->second.identity && found->second.identity->root==root && found->second.identity->context_type)attach_record_stream(found->second.identity);
        }
        // worker 上的建立方法只取預備槽（take_slot）：協調者本地與完整路徑可配置 heap，低於 256 個時補到 1024 個。
        if(!graphics_local() && slot_reuse && d3d11_worker_create_enabled() && bridge.free_slots.size()<256 && !bridge.objects.empty()){
            bridge.free_slots.reserve(1024);
            while(bridge.free_slots.size()<1024){const auto slot=allocate_heap(memory,16);if(!slot)break;bridge.free_slots.push_back(slot);}
        }
        // COM 的 AddRef／Release 佔呼叫大宗，原本要先比對數百個方法名稱才命中；兩者語義與介面種類無關，先行處理。
        // 仍在同一 try 內，例外與收尾（return_to）與一般路徑相同。
        if((symbol=="AddRef" || symbol=="Release") && (service.family=="internal-d3d11" || service.family=="internal-d3d10")){
            result=guest_reference();
        }else {
        // 每個 host 呼叫為同步且不可重入；手動 Enter 的範圍仍須跨客體排程保護。
        if(service.family=="internal-d3d11" && symbol!="Unsupported" && symbol!="QueryInterface" && symbol!="AddRef" && symbol!="Release" && symbol!="Enter" && symbol!="Leave") {
            const auto identity=object(arg(0)).identity;
            const auto device=identity->device?object(identity->device).identity:identity;
            if(device->protected_threads && device->lock_address) {
                const auto& lock=runtime_.critical_sections.at(device->lock_address);
                if(lock.owner && lock.owner!=threads_.current) {
                    auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::CriticalRetry;thread.wait.handles={device->lock_address};
                    schedule(state,memory);return std::nullopt;
                }
            }
        }
        // stage 順序與 GraphicsDraw::stages 相同；轉接器與共用處理器一起使用。
        const auto stage_index=[](std::string_view name)->unsigned {if(name.starts_with("VS"))return 0;if(name.starts_with("PS"))return 1;if(name.starts_with("GS"))return 2;if(name.starts_with("HS"))return 3;if(name.starts_with("DS"))return 4;return 5;};
        static const std::array<std::string,6> stage_names{"VS","PS","GS","HS","DS","CS"};
        // D3D11_FORMAT_SUPPORT／FORMAT_SUPPORT2 依共用後端（Metal）的實際能力；CheckFormatSupport 與 CheckFeatureSupport 共用。
        // 診斷對照：X64ARM_D3D11_FORMAT_CAPS=legacy 時回到 2026-10-24 前的格式能力回報（不含 BLENDABLE、typed UAV、MIP_AUTOGEN、
        // CPU_LOCKABLE、DISPLAY、GATHER 位元，FORMAT_SUPPORT2 為 0、D3D11_OPTIONS 全 FALSE），用於判斷能力回報改變對遊戲路徑的影響。
        static const bool legacy_format_caps=[]{const auto* value=std::getenv("X64ARM_D3D11_FORMAT_CAPS");return value && std::string_view(value)=="legacy";}();
        const auto format_support=[&](const std::shared_ptr<Identity>& device,std::uint32_t f){return detail::d3d_format_support(*device->native,f,legacy_format_caps);};
        const auto format_support2=[&](const std::shared_ptr<Identity>& device,std::uint32_t f){return detail::d3d_format_support2(*device->native,f,legacy_format_caps);};
        #include "d3d10_adapter.inc"
        #include "d3d11_1_adapter.inc"
        if(symbol=="DxgiSurfaceMap" || symbol=="DxgiSurfaceUnmap"){
            const auto surface=typed(arg(0),Kind::DxgiSurface);
            const bool mapping=symbol=="DxgiSurfaceMap";
            if(mapping){
                const auto flags=u32(2);
                if((flags!=1 && flags!=2 && flags!=3 && flags!=6) || !arg(1)){
                    original_arg.return_to(state,0x887a0001U);return std::nullopt;
                }
                const auto destination=arg(1);
                memory.check(GuestAddress{destination},pointer_size*2,Access::Write);
                const auto scratch=temporary(std::vector<std::uint8_t>(pointer_size+8));
                adapt(3,flags==6?4:flags);adapt(4,0);adapt(5,scratch);
                finish_adapter=[&,destination,scratch] {
                    memory.store(GuestAddress{destination},32,memory.load(GuestAddress{scratch+pointer_size},32));
                    memory.store(GuestAddress{destination+pointer_size},pointer_bits,memory.load(GuestAddress{scratch},pointer_bits));
                };
            }else if(!surface->subresource_maps.contains(0)){
                original_arg.return_to(state,0x887a0001U);return std::nullopt;
            }
            auto& device=*object(surface->device).identity;
            auto context=bridge.immediate_for(device);
            if(!context){context=create_immediate(device)->root;surface_context.pointer=context;}
            // DXGI 表面共用同一資源的 Map 狀態、GPU 同步及寫回。
            adapt(0,context);adapt(1,surface->root);adapt(2,0);symbol=mapping?"Map":"Unmap";
        }
        // D3D12 交換鏈的 DXGI 顯示家族（GetContainingOutput、Get／SetFullscreenState、GetFullscreenDesc、ResizeTarget、
        // GetRestrictToOutput、GetParent）：this 換成它在本橋接層的顯示身分後，由下方 D3D11 交換鏈的同一組處理器執行，
        // 全螢幕切換、視窗通知、輸出物件與收尾（fullscreen_activation、return_to）完全共用。
        if(service.family=="internal-d3d12-swap"){
            const auto display=bridge.display_swaps.find(original_arg(0));
            if(symbol=="DisplayRelease"){
                // D3D12 交換鏈最後一次 Release：銷毀顯示身分（仍在全螢幕時先還原視窗，與 D3D11 交換鏈釋放相同）。
                // 這是 invoke_d3d12 內的中途呼叫：不寫回返回值，錯誤也不得走到下方的 return_to。
                if(display!=bridge.display_swaps.end()){
                    const auto identity=display->second;bridge.display_swaps.erase(display);
                    try{release(identity->root);}
                    catch(const std::exception& error){
                        // 視窗無法還原（原生層拒絕）時仍要銷毀身分，否則殘留的全螢幕狀態會擋住之後的交換鏈。
                        bridge.last_error=error.what();if(std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS"))std::fprintf(stderr,"[d3d11] D3D12 交換鏈顯示身分釋放：%s\n",error.what());
                        identity->swap_fields->fullscreen=false;try{release(identity->root);}catch(const std::exception&){}
                    }
                }
                return std::nullopt;
            }
            if(display==bridge.display_swaps.end())throw std::invalid_argument("D3D12 交換鏈沒有顯示身分");
            adapt(0,display->second->root);
        }
        bool graphics_handled=false;
#include "d3d11_graphics_handlers.inc"
#include "d3d_device_layers.inc"
#include "d3d10_handlers.inc"
#include "d3d10_stateblock.inc"
#include "d3d10_effect_helpers.inc"
#include "d3d10_effect_create.inc"
#include "d3d10_effect_handlers.inc"
#include "d3d10_sprite_handlers.inc"
#include "d3d10_mesh_handlers.inc"
#include "d3dx11_save_handlers.inc"
#include "d3dx_texture_helpers.inc"
#include "d3dx11_load_handlers.inc"
#include "d3dx_texture_processor_handlers.inc"
#include "d3dx11_transfer_handlers.inc"
#include "d3dx_normal_map_handlers.inc"
#include "d3dx_sh_project_handlers.inc"
#include "d3dx_data_loader_handlers.inc"
        if(graphics_handled){}
        // 影片資源與圖形資源共用同一 COM 物件表及裝置生命週期。
        else if(symbol=="Unsupported")throw HostCallFault("尚未實作的 D3D11 COM 方法");
        else if(symbol=="CreateDXGIFactory" || symbol=="CreateDXGIFactory1") {
            output(1);memory.store(GuestAddress{arg(1)},pointer_bits,0);const auto guid=read_guid(memory,arg(0));
            if(!dxgi_factory_guid(guid) && guid!=IID_IUnknown)result=no_interface;
            else memory.store(GuestAddress{arg(1)},pointer_bits,create(Kind::Factory)->root);
#include "d3d11on12_handlers.inc"
        } else if(symbol=="D3D11CreateDevice" || symbol=="D3D11CreateDeviceAndSwapChain") {
            const bool with_swap=symbol=="D3D11CreateDeviceAndSwapChain";const unsigned od=with_swap?9:7,ol=with_swap?10:8,oc=with_swap?11:9;
            if(with_swap && arg(8)){output(8);write_pointer(arg(8),0);}
            if(arg(od))output(od);if(arg(oc))output(oc);if(arg(ol))memory.check(GuestAddress{arg(ol)},4,Access::Write);
            if(arg(od))memory.store(GuestAddress{arg(od)},pointer_bits,0);if(arg(oc))memory.store(GuestAddress{arg(oc)},pointer_bits,0);
            const auto level=!arg(4) && !u32(5)?0xb000U:feature_level(arg(4),u32(5),false);
            if(arg(2) || u32(6)!=7 || (u32(3)&~0x8e3U) || !level || (arg(0)?u32(1)!=0:u32(1)!=1))result=invalid;
            else {
                auto device=make_hardware_device(false,u32(3),level,arg(0));
                std::uint64_t context=0;
                try {if(arg(oc))context=create_immediate(*device)->root;}
                catch(...) {release(device->root);throw;}
                if(arg(od))memory.store(GuestAddress{arg(od)},pointer_bits,device->root);
                if(arg(ol))memory.store(GuestAddress{arg(ol)},32,level);
                if(arg(oc))memory.store(GuestAddress{arg(oc)},pointer_bits,context);
                if(with_swap){try{if(arg(8)){require(arg(7)!=0);const auto swap=make_swap(device,0,arg(7),0,false);write_pointer(arg(8),swap->root);}}catch(...){
                    if(arg(od))write_pointer(arg(od),0);if(arg(oc))write_pointer(arg(oc),0); // 失敗時不留下已釋放的介面。
                    if(context)release(context);release(device->root);throw;}}
                if(!arg(od))release(device->root);
            }
        } else if(symbol=="QueryInterface") {
            const auto value=object(arg(0));const auto id=value.identity;const auto guid=read_guid(memory,arg(1));output(2);memory.store(GuestAddress{arg(2)},pointer_bits,0);
            // 從 DXGI 資源介面查回 Direct3D 資源須回到原生 vtable，保留同一 controlling IUnknown。
            Kind target=value.kind==Kind::DxgiSurface || value.kind==Kind::DxgiResource?id->kind:value.kind;
            bool supported=false;auto source=id; // 立即內容的多執行緒保護介面屬於裝置。
            if(id->effect_fields.peek().effect_is_pool){target=Kind::EffectPool10;supported=guid==IID_IUnknown || guid==d3d10_guid::IID_ID3D10EffectPool;}
            else if(guid==IID_IUnknown){target=id->kind;supported=true;}
            else if(id->api10){
                switch(id->kind){
                case Kind::Mesh10:supported=guid==d3d10_guid::IID_ID3DX10Mesh;break;
                case Kind::MeshBuffer10:supported=guid==d3d10_guid::IID_ID3DX10MeshBuffer;break;
                case Kind::Font10:supported=guid==d3d10_guid::IID_ID3DX10Font;break;
                case Kind::Sprite10:supported=guid==d3d10_guid::IID_ID3DX10Sprite;break;
                case Kind::Effect10:supported=guid==d3d10_guid::IID_ID3D10Effect;break;
                case Kind::SwapChain:supported=guid==IID_IDXGISwapChain || guid==IID_IDXGISwapChain1 || guid==IID_IDXGIDeviceSubObject || guid==IID_IDXGIObject;break;
                case Kind::StateBlock10:supported=guid==d3d10_guid::IID_ID3D10StateBlock;break;
                case Kind::Device:supported=guid==d3d10_guid::IID_ID3D10Device || guid==d3d10_guid::IID_ID3D10Device1;break;
                case Kind::Texture:supported=guid==d3d10_guid::IID_ID3D10Texture2D;break;
                case Kind::BufferObject:supported=guid==d3d10_guid::IID_ID3D10Buffer;break;
                case Kind::Texture1D:supported=guid==d3d10_guid::IID_ID3D10Texture1D;break;
                case Kind::Texture3D:supported=guid==d3d10_guid::IID_ID3D10Texture3D;break;
                case Kind::ShaderResource:supported=guid==d3d10_guid::IID_ID3D10ShaderResourceView || guid==d3d10_guid::IID_ID3D10ShaderResourceView1;break;
                case Kind::RenderTarget:supported=guid==d3d10_guid::IID_ID3D10RenderTargetView;break;
                case Kind::DepthView:supported=guid==d3d10_guid::IID_ID3D10DepthStencilView;break;
                case Kind::VertexShader:supported=guid==d3d10_guid::IID_ID3D10VertexShader;break;
                case Kind::PixelShader:supported=guid==d3d10_guid::IID_ID3D10PixelShader;break;
                case Kind::GeometryShader:supported=guid==d3d10_guid::IID_ID3D10GeometryShader;break;
                case Kind::Layout:supported=guid==d3d10_guid::IID_ID3D10InputLayout;break;
                case Kind::Blend:supported=guid==d3d10_guid::IID_ID3D10BlendState || guid==d3d10_guid::IID_ID3D10BlendState1;break;
                case Kind::DepthState:supported=guid==d3d10_guid::IID_ID3D10DepthStencilState;break;
                case Kind::Raster:supported=guid==d3d10_guid::IID_ID3D10RasterizerState;break;
                case Kind::Sampler:supported=guid==d3d10_guid::IID_ID3D10SamplerState;break;
                case Kind::Query:supported=guid==d3d10_guid::IID_ID3D10Query;break;
                case Kind::Predicate:supported=guid==d3d10_guid::IID_ID3D10Predicate;break;
                default:break;}
                if(child(id->kind) && guid==d3d10_guid::IID_ID3D10DeviceChild)supported=true;
                if(resource_kind(id->kind) && guid==d3d10_guid::IID_ID3D10Resource)supported=true;
                if(graphics_view_kind(id->kind) && guid==d3d10_guid::IID_ID3D10View)supported=true;
                if(id->kind==Kind::Device){if(dxgi_device_guid(guid) || guid==IID_IDXGIObject){target=Kind::DxgiDevice;supported=true;}if(guid==IID_ID3D10Multithread){target=Kind::Multithread;supported=true;}}
            } else if(id->kind==Kind::Device){
                if(guid==on12_iid && !id->swap_fields->on12_refs.empty()){target=Kind::On12Device;supported=true;}
                // ID3D11Device1～5 的 vtable 是同一份延伸表。
                if(guid==IID_ID3D11Device || guid==IID_ID3D11Device1 || guid==IID_ID3D11Device2 || guid==IID_ID3D11Device3 ||
                   guid==IID_ID3D11Device4 || guid==IID_ID3D11Device5){target=Kind::Device;supported=true;}
                if(dxgi_device_guid(guid) || guid==IID_IDXGIObject){target=Kind::DxgiDevice;supported=true;}
                if(guid==IID_ID3D11VideoDevice){target=Kind::VideoDevice;supported=true;}
                if(guid==IID_ID3D10Multithread){target=Kind::Multithread;supported=true;}
            } else if(id->kind==Kind::Context){
                if(guid==IID_ID3D11DeviceContext || guid==IID_ID3D11DeviceChild || guid==IID_ID3D11DeviceContext1 || guid==IID_ID3D11DeviceContext2 ||
                   guid==IID_ID3D11DeviceContext3 || guid==IID_ID3D11DeviceContext4){target=Kind::Context;supported=true;}
                if(guid==IID_ID3DUserDefinedAnnotation){target=Kind::Annotation;supported=true;}
                if(guid==IID_ID3D11VideoContext){target=Kind::VideoContext;supported=true;}
                // ID3D10Multithread（與 ID3D11Multithread 同一 IID）可由裝置或裝置內容取得，保護狀態與鎖是同一份：回傳裝置 identity 上的介面。
                // 仁王在 D3D11CreateDevice 後直接對立即內容查詢，拿不到就以致命錯誤中止。
                if(guid==IID_ID3D10Multithread && id->device){source=object(id->device).identity;target=Kind::Multithread;supported=true;}
            } else if(id->kind==Kind::Texture)supported=guid==IID_ID3D11Texture2D || guid==IID_ID3D11Texture2D1 || guid==IID_ID3D11Resource || guid==IID_ID3D11DeviceChild;
            else if(id->kind==Kind::Fence)supported=guid==IID_ID3D11Fence || guid==IID_ID3D11DeviceChild;
            else if(id->kind==Kind::ContextState)supported=guid==IID_ID3DDeviceContextState || guid==IID_ID3D11DeviceChild;
            else if(id->kind==Kind::Decoder)supported=guid==IID_ID3D11VideoDecoder || guid==IID_ID3D11DeviceChild;
            else if(id->kind==Kind::View)supported=guid==(id->video_fields->video_role==1?IID_ID3D11VideoProcessorInputView:id->video_fields->video_role==2?IID_ID3D11VideoProcessorOutputView:IID_ID3D11VideoDecoderOutputView) || guid==IID_ID3D11View || guid==IID_ID3D11DeviceChild;
            else if(id->kind==Kind::VideoEnumerator)supported=guid==IID_ID3D11VideoProcessorEnumerator || guid==IID_ID3D11DeviceChild;
            else if(id->kind==Kind::VideoProcessor)supported=guid==IID_ID3D11VideoProcessor || guid==IID_ID3D11DeviceChild;
            else if(id->kind==Kind::Reflection){
                supported=supports_shader_reflection(id->sequence,guid);
                target=guid==d3d10_guid::IID_ID3D10ShaderReflection1?Kind::Reflection10_1:Kind::Reflection;
            }
            else if(id->kind==Kind::Blob)supported=guid==IID_ID3D10Blob;
            else if(id->kind==Kind::Factory)supported=dxgi_factory_guid(guid) || guid==IID_IDXGIObject;
            else if(id->kind==Kind::Adapter)supported=dxgi_adapter_guid(guid) || guid==IID_IDXGIObject;
#include "d3d11_graphics_query.inc"
            if(resource_kind(id->kind) && (guid==IID_IDXGIResource || guid==IID_IDXGIDeviceSubObject || guid==IID_IDXGIObject)){target=Kind::DxgiResource;supported=true;}
            if(guid==IID_IDXGISurface && id->kind==Kind::Texture && id->resource &&
               id->resource->desc.levels==1 && id->resource->desc.layers==1){target=Kind::DxgiSurface;supported=true;}
            if(value.kind==Kind::DxgiSurface && (guid==IID_IDXGIDeviceSubObject || guid==IID_IDXGIObject)){target=Kind::DxgiSurface;supported=true;}
            // 診斷 X64ARM_TRACE_D3D11_QI=1：依（物件種類、IID 前 8 位元組、是否支援、介面是否已建立）統計 QueryInterface，每 2000 次列出前幾名。
            if(static const bool trace_qi=std::getenv("X64ARM_TRACE_D3D11_QI")!=nullptr;trace_qi){
                static std::mutex trace_mutex;static std::map<std::string,std::uint64_t> counts;static std::uint64_t total=0;const std::lock_guard lock(trace_mutex);
                char key[96];std::snprintf(key,sizeof key,"kind=%d target=%d iid=%016llx supported=%d cached=%d",static_cast<int>(id->kind),static_cast<int>(target),
                    static_cast<unsigned long long>(memory.load(GuestAddress{arg(1)},64)),supported?1:0,supported && source->interfaces.contains(target)?1:0);
                ++counts[key];
                if(!(++total%2000)){std::vector<std::pair<std::uint64_t,std::string>> rows;for(const auto& [k,v]:counts)rows.emplace_back(v,k);std::sort(rows.rbegin(),rows.rend());
                    for(std::size_t n=0;n<std::min<std::size_t>(rows.size(),6);++n)std::fprintf(stderr,"[d3d11_qi] %llu %s\n",static_cast<unsigned long long>(rows[n].first),rows[n].second.c_str());}
            }
            if(!supported){
                result=no_interface;
                if(id->swap_fields.peek().dxgi_layer){
                    const auto table=memory.load(GuestAddress{id->swap_fields->dxgi_layer},pointer_bits);
                    const auto callback=memory.load(GuestAddress{table},pointer_bits);
                    memory.check(GuestAddress{callback},1,Access::Execute);
                    layer_query=GuestCallback{callback,{id->swap_fields->dxgi_layer,arg(1),arg(2)}};
                }
            }
            else {const auto pointer=interface(source,target);hold(pointer);memory.store(GuestAddress{arg(2)},pointer_bits,pointer);}
        } else if(symbol=="AddRef" || symbol=="Release")result=guest_reference();
        else if(symbol=="GetDevice") {auto id=object(arg(0)).identity;output(1);if(!id->device)throw HostCallFault("D3D11 child 沒有所屬裝置");hold(id->device);memory.store(GuestAddress{arg(1)},pointer_bits,id->device);}
        else if(symbol=="GetImmediateContext") {
            auto id=typed(arg(0),Kind::Device);output(1);auto context=bridge.immediate_for(*id);
            if(context)hold(context);else context=create_immediate(*id)->root;memory.store(GuestAddress{arg(1)},pointer_bits,context);
        } else if(symbol=="GetFeatureLevel" || symbol=="GetCreationFlags" || symbol=="GetDeviceRemovedReason") {
            auto id=typed(arg(0),Kind::Device);result=symbol=="GetFeatureLevel"?id->feature_level:symbol=="GetCreationFlags"?id->creation_flags:0;
        } else if(symbol=="SetMultithreadProtected" || symbol=="GetMultithreadProtected" || symbol=="Enter" || symbol=="Leave") {
            auto id=typed(arg(0),Kind::Multithread);result=id->protected_threads;
            if(symbol=="SetMultithreadProtected"){
                const bool enabled=arg(1)!=0;
                if(resource_queries_enabled() && !x86_ && !id->api10){
                    if(auto* cell=detail::guest_reference::cell(memory,id->counter+4))
                        std::atomic_ref(*cell).store(enabled,std::memory_order_release);
                    else memory.store(GuestAddress{id->counter+4},32,enabled);
                }
                id->protected_threads=enabled;
            }
            else if(symbol=="Enter" || symbol=="Leave") {
                if(!id->lock_address) {
                    if(symbol=="Leave")throw HostCallFault("D3D11 Leave 沒有對應的 Enter");
                    id->allocations.reserve(id->allocations.size()+1);
                    const auto address=allocate_heap(memory,x86_?24:40);if(!address)throw std::bad_alloc{};
                    try {runtime_.critical_sections.emplace(address,CriticalSection{});}
                    catch(...) {(void)free_heap(memory,address,state);throw;}
                    id->allocations.push_back(address);id->lock_address=address;
                }
                auto& section=runtime_.critical_sections.at(id->lock_address);
                if(symbol=="Leave") {
                    if(section.owner!=threads_.current || !section.recursion)throw HostCallFault("執行緒未持有 D3D11 裝置鎖");
                    if(!--section.recursion)section.owner=0;
                } else if(!section.owner || section.owner==threads_.current) {
                    if(section.recursion==UINT32_MAX)throw HostCallFault("D3D11 Enter 遞迴過深");
                    section.owner=threads_.current;++section.recursion;
                } else {
                    auto& thread=threads_.items.at(threads_.current);thread.status=ThreadStatus::Waiting;thread.wait={};thread.wait.kind=ThreadWaitKind::Critical;thread.wait.handles={id->lock_address};
                    schedule(state,memory);return std::nullopt;
                }
                memory.store(GuestAddress{id->lock_address+(x86_?4:8)},32,section.recursion-1U);memory.store(GuestAddress{id->lock_address+(x86_?8:12)},32,section.recursion);memory.store(GuestAddress{id->lock_address+(x86_?12:16)},pointer_bits,section.owner);
            }
        } else if(symbol=="EnumAdapters") {
            (void)typed(arg(0),Kind::Factory);output(2);memory.store(GuestAddress{arg(2)},pointer_bits,0);
            if(u32(1))result=not_found;else memory.store(GuestAddress{arg(2)},pointer_bits,create(Kind::Adapter,arg(0))->root);
        } else if(symbol=="EnumAdapterByLuid" || symbol=="EnumAdapterByGpuPreference") {
            // LUID 是跨 DXGI／DXCore／D3D12 的配接器身分，不能忽略呼叫端指定的值。
            const bool by_luid=symbol=="EnumAdapterByLuid";const auto riid=arg(by_luid?2:3);const unsigned out=by_luid?3U:4U;
            (void)typed(arg(0),Kind::Factory);output(out);memory.store(GuestAddress{arg(out)},pointer_bits,0);const auto guid=read_guid(memory,riid);
            if(!by_luid && u32(2)>2)result=invalid;
            else if((by_luid && arg(1)!=display_identity::adapter_luid && arg(1)!=display_identity::warp_adapter_luid) || (!by_luid && u32(1)))result=not_found;
            else if(guid!=IID_IUnknown && !dxgi_adapter_guid(guid) && guid!=IID_IDXGIObject)result=no_interface;
            else {auto adapter=create(Kind::Adapter,arg(0));adapter->warp_adapter=by_luid && arg(1)==display_identity::warp_adapter_luid;memory.store(GuestAddress{arg(out)},pointer_bits,adapter->root);}
        } else if(symbol=="EnumWarpAdapter") {
            // WARP 身分的配接器（見 display_identity::warp_adapter_description）：如實標示為軟體配接器，裝置仍由 Metal 執行。
            (void)typed(arg(0),Kind::Factory);output(2);memory.store(GuestAddress{arg(2)},pointer_bits,0);const auto guid=read_guid(memory,arg(1));
            if(guid!=IID_IUnknown && !dxgi_adapter_guid(guid) && guid!=IID_IDXGIObject)result=no_interface;
            else {auto adapter=create(Kind::Adapter,arg(0));adapter->warp_adapter=true;memory.store(GuestAddress{arg(2)},pointer_bits,adapter->root);}
        } else if(symbol=="CreateSoftwareAdapter") {
            // 模組必須是實作顯示驅動程式介面的軟體光柵器；本機的繪圖一律由 Metal 執行，不載入 Windows 的使用者模式顯示驅動程式。
            // WARP 身分的配接器由 EnumWarpAdapter 取得。
            (void)typed(arg(0),Kind::Factory);output(2);memory.store(GuestAddress{arg(2)},pointer_bits,0);
            result=arg(1)?0x887a0004U:invalid; // DXGI_ERROR_UNSUPPORTED
        } else if(symbol=="FactoryGetCreationFlags"){(void)typed(arg(0),Kind::Factory);result=0;}
        else if(symbol=="FactoryCheckFeatureSupport") {
            // DXGI_FEATURE_PRESENT_ALLOW_TEARING：可變更新率撕裂呈現不支援。
            (void)typed(arg(0),Kind::Factory);if(u32(1)!=0 || u32(3)!=4 || !arg(2))result=invalid;else memory.store(GuestAddress{arg(2)},32,0);
        } else if(symbol=="RegisterAdaptersChangedEvent") {
            (void)typed(arg(0),Kind::Factory);if(!arg(1) || !arg(2))result=invalid;else memory.store(GuestAddress{arg(2)},32,1);
        } else if(symbol=="UnregisterAdaptersChangedNotification"){(void)typed(arg(0),Kind::Factory);}
        else if(symbol=="IsWindowedStereoEnabled"){(void)typed(arg(0),Kind::Factory);result=0;} // macOS 沒有視窗化立體顯示。
        else if(symbol=="RegisterStereoStatusWindow" || symbol=="RegisterOcclusionStatusWindow" ||
                symbol=="RegisterStereoStatusEvent" || symbol=="RegisterOcclusionStatusEvent") {
            // 立體模式不存在、Present 不回報 DXGI_STATUS_OCCLUDED，狀態不會改變，因此登記後不會送出通知；
            // 仍驗證視窗／事件並配發可註銷的 cookie，與 Windows 在狀態未變時的行為一致。
            (void)typed(arg(0),Kind::Factory);const bool window=symbol.ends_with("Window");const unsigned out=window?3U:2U;
            static std::uint32_t next_status_cookie=1;
            if(!arg(out))result=invalid;
            else if(window && !gui_.windows.contains(arg(1)))result=invalid;
            else if(!window){const auto event=runtime_.wait_objects.find(arg(1));if(event==runtime_.wait_objects.end() || event->second.kind!=WaitObject::Kind::Event)result=invalid;}
            if(arg(out)){memory.check(GuestAddress{arg(out)},4,Access::Write);memory.store(GuestAddress{arg(out)},32,result?0U:next_status_cookie++);}
        } else if(symbol=="UnregisterStereoStatus" || symbol=="UnregisterOcclusionStatus"){(void)typed(arg(0),Kind::Factory);}
        else if(symbol=="GetSharedResourceAdapterLuid") {
            (void)typed(arg(0),Kind::Factory);
            const auto found=bridge.shared_resource(arg(1));
            if(!arg(2) || !found || found->resource.expired())result=invalid;
            else {memory.check(GuestAddress{arg(2)},8,Access::Write);memory.store(GuestAddress{arg(2)},64,display_identity::adapter_luid);}
        } else if(symbol=="CreateSwapChainForCoreWindow") {
            // 桌面程序沒有 CoreWindow；與非 UWP 環境相同回 DXGI_ERROR_INVALID_CALL。
            (void)typed(arg(0),Kind::Factory);output(5);memory.store(GuestAddress{arg(5)},pointer_bits,0);result=0x887a0001U;
        }
        else if(symbol=="AdapterCheckInterfaceSupport") {
            (void)typed(arg(0),Kind::Adapter);const auto guid=read_guid(memory,arg(1));
            if(guid!=IID_IDXGIDevice && guid!=IID_ID3D11Device)result=not_supported;
            else if(arg(2))memory.store(GuestAddress{arg(2)},64,display_identity::reported_version_number());
        } else if(symbol=="DxgiGetParent") {
            const auto value=object(arg(0));const auto guid=read_guid(memory,arg(1));output(2);memory.store(GuestAddress{arg(2)},pointer_bits,0);
            std::uint64_t parent=0;Kind kind=Kind::Factory;
            if(value.kind==Kind::DxgiDevice){parent=device_adapter(value.identity);kind=Kind::Adapter;}
            else if(value.kind==Kind::Adapter || value.kind==Kind::Output){parent=value.identity->device;kind=value.kind==Kind::Output?Kind::Adapter:Kind::Factory;}
            else if(value.kind==Kind::SwapChain)parent=value.identity->factory;
            else if(value.kind==Kind::DxgiResource || value.kind==Kind::DxgiSurface){parent=interface(object(value.identity->device).identity,Kind::DxgiDevice);kind=Kind::DxgiDevice;}
            const bool supported=guid==IID_IUnknown || guid==IID_IDXGIObject ||
                (kind==Kind::Adapter && dxgi_adapter_guid(guid)) ||
                (kind==Kind::Factory && dxgi_factory_guid(guid)) ||
                (kind==Kind::DxgiDevice && dxgi_device_guid(guid));
            if(!parent || !supported)result=no_interface;
            else {hold(parent);memory.store(GuestAddress{arg(2)},pointer_bits,parent);}
        } else if(symbol=="AdapterGetDesc" || symbol=="AdapterGetDesc1" || symbol=="AdapterGetDesc2" || symbol=="AdapterGetDesc3") {
            const auto adapter=typed(arg(0),Kind::Adapter);
            if(!arg(1))result=invalid;
            else {
                auto desc=adapter->warp_adapter?display_identity::warp_adapter_description(x86_,gpu_memory_stats().limit):display_identity::adapter_description(x86_,gpu_memory_stats().limit);
                if(!adapter->warp_adapter)display_identity::apply_dedicated_video_memory(desc,x86_,gpu_memory_stats().limit);
                memory.write(GuestAddress{arg(1)},std::span(desc).first(display_identity::adapter_description_size(symbol,x86_)));
            }
        } else if(symbol=="QueryVideoMemoryInfo" || symbol=="SetVideoMemoryReservation") {
            (void)typed(arg(0),Kind::Adapter);
            if(u32(1) || u32(2)>1)result=invalid;
            else if(symbol=="SetVideoMemoryReservation")result=set_gpu_memory_reservation(u32(2)==0,arg(3))?0:invalid;
            else if(!arg(3))result=invalid;
            else {
                const auto budget=gpu_memory_budget(u32(2)==0);
                const std::array<std::uint64_t,4> values{budget.budget,budget.usage,budget.available,budget.reservation};
                memory.check(GuestAddress{arg(3)},32,Access::Write);
                for(unsigned i=0;i<4;++i)memory.store(GuestAddress{arg(3)+8*i},64,values[i]);
            }
        } else if(symbol=="RegisterHardwareContentProtectionTeardownStatusEvent" || symbol=="RegisterVideoMemoryBudgetChangeNotificationEvent") {
            (void)typed(arg(0),Kind::Adapter);
            // 固定的程序 GPU 配額沒有動態預算通知；目前也未提供硬體保護工作階段。
            // 不回傳虛構 cookie 讓應用程式誤以為已訂閱事件。
            if(!arg(2))result=invalid;else {memory.store(GuestAddress{arg(2)},32,0);result=not_supported;}
        } else if(symbol=="UnregisterHardwareContentProtectionTeardownStatus" || symbol=="UnregisterVideoMemoryBudgetChangeNotification") {
            (void)typed(arg(0),Kind::Adapter);
        } else if(symbol=="FactoryIsCurrent"){(void)typed(arg(0),Kind::Factory);result=1;}
        else if(symbol=="CheckFormatSupport") {
            (void)typed(arg(0),Kind::Device);memory.check(GuestAddress{arg(2)},4,Access::Write);
            memory.store(GuestAddress{arg(2)},32,u32(1)==103?0x08000020U:0);if(u32(1)!=103)result=not_supported;
        } else if(symbol=="CreateTexture2D") {
            auto device=typed(arg(0),Kind::Device);if(arg(3)){output(3);memory.store(GuestAddress{arg(3)},pointer_bits,0);}
            const auto bytes=read_bytes(memory,arg(1),44);std::array<std::uint32_t,11> desc{};for(unsigned i=0;i<11;++i)desc[i]=word(bytes,4*i);
            const auto size=std::uint64_t{desc[0]}*desc[1]*3/2;
            if(!desc[0] || !desc[1] || desc[0]>4096 || desc[1]>4096 || (desc[0]%2) || (desc[1]%2) || desc[2]!=1 || !desc[3] || desc[3]>128 || desc[4]!=103 || desc[5]!=1 || desc[6] || (desc[7]!=0 && desc[7]!=2 && desc[7]!=3) || (desc[8]&~0x200U) || (desc[9]&~0x30000U) || desc[10])result=invalid;
            // DYNAMIC：只能由 CPU 經 WRITE_DISCARD 寫入，必須帶繫結旗標且只有一個子資源（軟體解碼的影格上傳後交給影片處理器）。
            else if((desc[7]==0 && desc[9]) || (desc[7]==3 && desc[8]) || (desc[7]==2 && (desc[9]!=0x10000U || !desc[8] || desc[3]!=1)))result=invalid;
            else {
                std::vector<std::vector<std::uint8_t>> pixels(desc[3]);bool valid=true;
                if(arg(2))for(unsigned index=0;index<desc[3];++index){
                    const auto initial=arg(2)+index*(x86_?12U:24U),pointer=memory.load(GuestAddress{initial},pointer_bits);
                    const auto pitch=memory.load(GuestAddress{initial+pointer_bits/8U},32);const auto rows=desc[1]+desc[1]/2;
                    if(!pointer || pitch<desc[0] || pitch*rows>256U*1024U*1024U){valid=false;break;}
                    pixels[index].resize(static_cast<std::size_t>(size));
                    for(unsigned y=0;y<rows;++y)memory.read(GuestAddress{pointer+y*pitch},std::span(pixels[index]).subspan(static_cast<std::size_t>(y)*desc[0],desc[0]));
                }
                if(!valid)result=invalid;
                else if(!arg(3))result=1; // S_FALSE：合法的僅驗證呼叫。
                else {auto allocation=reserve_gpu_memory(static_cast<std::size_t>(size*desc[3]));std::vector<std::uint64_t> generations(desc[3]);auto texture=create(Kind::Texture,device->root);texture->gpu_allocation=std::move(allocation);texture->texture_desc=desc;texture->pixels=std::move(pixels);texture->video_fields->video_frames.resize(desc[3]);texture->generations=std::move(generations);memory.store(GuestAddress{arg(3)},pointer_bits,texture->root);}
            }
        } else if(symbol=="TextureGetDesc" || symbol=="Texture2DGetDesc1") {
            // D3D11_TEXTURE2D_DESC1 只多 TextureLayout；建立時只接受 UNDEFINED。
            write_texture_desc(memory,*typed(arg(0),Kind::Texture),arg(1),symbol=="Texture2DGetDesc1");
        } else if(symbol=="ResourceGetType") {(void)typed(arg(0),Kind::Texture);memory.store(GuestAddress{arg(1)},32,3);}
        else if(symbol=="GetVideoDecoderProfileCount") {(void)typed(arg(0),Kind::VideoDevice);result=video::hardware_decode_supported(video::Codec::H264)?1:0;}
        else if(symbol=="GetVideoDecoderProfile") {
            (void)typed(arg(0),Kind::VideoDevice);if(u32(1))result=invalid;else memory.write(GuestAddress{arg(2)},D3D11_DECODER_PROFILE_H264_VLD_NOFGT);
        } else if(symbol=="CheckVideoDecoderFormat") {
            (void)typed(arg(0),Kind::VideoDevice);const auto matches=read_guid(memory,arg(1))==D3D11_DECODER_PROFILE_H264_VLD_NOFGT && u32(2)==103;
            memory.store(GuestAddress{arg(3)},32,matches?1:0);
        } else if(symbol=="GetVideoDecoderConfigCount" || symbol=="GetVideoDecoderConfig") {
            (void)typed(arg(0),Kind::VideoDevice);const auto desc=read_bytes(memory,arg(1),28);
            if(symbol=="GetVideoDecoderConfigCount")memory.store(GuestAddress{arg(2)},32,valid_decoder_desc(desc)?1:0);
            else if(!valid_decoder_desc(desc) || u32(2))result=invalid;else memory.write(GuestAddress{arg(3)},decoder_config());
        } else if(symbol=="CreateVideoDecoder") {
            auto device=typed(arg(0),Kind::VideoDevice);output(3);memory.store(GuestAddress{arg(3)},pointer_bits,0);
            auto desc=read_bytes(memory,arg(1),28),config=read_bytes(memory,arg(2),100);
            if(!valid_decoder_desc(desc) || config!=decoder_config())result=invalid;
            else {auto decoder=create(Kind::Decoder,device->root);decoder->desc=std::move(desc);decoder->video_fields->config=std::move(config);memory.store(GuestAddress{arg(3)},pointer_bits,decoder->root);}
        } else if(symbol=="CreateVideoDecoderOutputView") {
            auto device=typed(arg(0),Kind::VideoDevice),texture=typed(arg(1),Kind::Texture);output(3);memory.store(GuestAddress{arg(3)},pointer_bits,0);auto desc=read_bytes(memory,arg(2),24);
            if(texture->device!=device->root || !std::equal(D3D11_DECODER_PROFILE_H264_VLD_NOFGT.begin(),D3D11_DECODER_PROFILE_H264_VLD_NOFGT.end(),desc.begin()) || word(desc,16)!=1 || word(desc,20)>=texture->pixels.size() || !(texture->texture_desc[8]&0x200))result=invalid;
            else {auto view=create(Kind::View,device->root);view->texture=arg(1);view->internal_texture=true;retain(arg(1));view->slice=word(desc,20);view->view_desc=std::move(desc);memory.store(GuestAddress{arg(3)},pointer_bits,view->root);}
        } else if(symbol=="ViewGetDesc"){auto id=typed(arg(0),Kind::View);memory.write(GuestAddress{arg(1)},id->view_desc);}
        else if(symbol=="ViewGetResource"){auto id=typed(arg(0),Kind::View);output(1);hold(id->texture);memory.store(GuestAddress{arg(1)},pointer_bits,id->texture);}
        else if(symbol=="GetCreationParameters") {auto id=typed(arg(0),Kind::Decoder);memory.check(GuestAddress{arg(1)},28,Access::Write);memory.check(GuestAddress{arg(2)},100,Access::Write);memory.write(GuestAddress{arg(1)},id->desc);memory.write(GuestAddress{arg(2)},id->video_fields->config);}
        else if(symbol=="DecoderBeginFrame") {
            auto context=typed(arg(0),Kind::VideoContext),decoder=typed(arg(1),Kind::Decoder),view=typed(arg(2),Kind::View);
            if(context->device!=decoder->device || view->device!=decoder->device || view->video_fields->video_role || decoder->video_fields->frame_active || u32(3) || arg(4))result=invalid;
            else {decoder->video_fields->frame_active=true;decoder->video_fields->submitted=false;decoder->current_view=arg(2);retain(arg(2));for(auto& [type,buffer]:decoder->video_fields->buffers){(void)type;buffer.submitted.clear();}}
        } else if(symbol=="GetDecoderBuffer") {
            auto context=typed(arg(0),Kind::VideoContext),decoder=typed(arg(1),Kind::Decoder);
            memory.check(GuestAddress{arg(3)},4,Access::Write);output(4);memory.store(GuestAddress{arg(3)},32,0);memory.store(GuestAddress{arg(4)},pointer_bits,0);
            const auto type=u32(2);
            if(context->device!=decoder->device || !decoder->video_fields->frame_active || (type!=0 && type!=4 && type!=5 && type!=6))result=invalid;
            else {
                auto& buffer=decoder->video_fields->buffers[type];
                if(buffer.acquired)result=invalid;
                else {
                    if(!buffer.address){decoder->allocations.reserve(decoder->allocations.size()+1);buffer.capacity=type==0?4096U:type==4?4096U:type==5?65536U:16U*1024U*1024U;buffer.address=allocate_heap(memory,buffer.capacity);if(!buffer.address)throw std::bad_alloc{};decoder->allocations.push_back(buffer.address);}
                    buffer.acquired=true;memory.store(GuestAddress{arg(3)},32,buffer.capacity);memory.store(GuestAddress{arg(4)},pointer_bits,buffer.address);
                }
            }
        } else if(symbol=="ReleaseDecoderBuffer") {
            auto context=typed(arg(0),Kind::VideoContext),decoder=typed(arg(1),Kind::Decoder);const auto buffer=decoder->video_fields->buffers.find(u32(2));
            if(context->device!=decoder->device || !decoder->video_fields->frame_active || buffer==decoder->video_fields->buffers.end() || !buffer->second.acquired)result=invalid;else buffer->second.acquired=false;
        } else if(symbol=="SubmitDecoderBuffers") {
            auto context=typed(arg(0),Kind::VideoContext),decoder=typed(arg(1),Kind::Decoder);
            if(context->device!=decoder->device || !decoder->video_fields->frame_active || !u32(2) || u32(2)>4)result=invalid;
            else {
                std::map<std::uint32_t,std::vector<std::uint8_t>> copies;
                for(unsigned i=0;i<u32(2);++i){
                    const unsigned descriptor_size=x86_?64:72;const auto desc=read_bytes(memory,arg(3)+descriptor_size*i,descriptor_size);const auto type=word(desc,0),offset=word(desc,8),size=word(desc,12);const auto buffer=decoder->video_fields->buffers.find(type);
                    if(buffer==decoder->video_fields->buffers.end() || buffer->second.acquired || !size || offset>buffer->second.capacity || size>buffer->second.capacity-offset || word(desc,4) || word(desc,36) || std::any_of(desc.begin()+40,desc.begin()+(x86_?64:68),[](auto byte){return byte!=0;}) || copies.contains(type) || !buffer->second.submitted.empty())throw std::invalid_argument("D3D11 decoder buffer 描述不合法或含加密資料");
                    copies.emplace(type,read_bytes(memory,buffer->second.address+offset,size));
                }
                for(auto& [type,bytes]:copies)decoder->video_fields->buffers.at(type).submitted=std::move(bytes);
                constexpr std::array<unsigned,4> required_types{0,4,5,6};
                decoder->video_fields->submitted=std::all_of(required_types.begin(),required_types.end(),[&](auto type){return decoder->video_fields->buffers.contains(type) && !decoder->video_fields->buffers.at(type).submitted.empty();});
            }
        } else if(symbol=="DecoderEndFrame") {
            auto context=typed(arg(0),Kind::VideoContext),decoder=typed(arg(1),Kind::Decoder);
            if(context->device!=decoder->device || !decoder->video_fields->frame_active)result=invalid;
            else {
                const auto current_view=decoder->current_view;decoder->video_fields->frame_active=false;decoder->current_view=0;
                try {
                    if(!decoder->video_fields->submitted)throw std::invalid_argument("D3D11 frame 尚未提交完整 buffer");
                    auto view=typed(current_view,Kind::View),texture=typed(view->texture,Kind::Texture);
                    const auto packet=video::convert_dxva_h264(decoder->video_fields->buffers.at(0).submitted,decoder->video_fields->buffers.at(4).submitted,decoder->video_fields->buffers.at(5).submitted,decoder->video_fields->buffers.at(6).submitted);
                    if(packet.target_surface!=view->slice || packet.coded_width!=word(decoder->desc,16) || packet.coded_height!=word(decoder->desc,20) || packet.coded_width>texture->texture_desc[0] || packet.coded_height>texture->texture_desc[1])throw std::invalid_argument("DXVA picture 與 decoder/output surface 尺寸或索引不符");
                    if(packet.idr)decoder->video_fields->reference_poc.clear();
                    for(const auto& reference:packet.references){
                        const auto found=decoder->video_fields->reference_poc.find(reference.surface);
                        if(found==decoder->video_fields->reference_poc.end() || reference.surface>=texture->generations.size() || found->second.poc!=reference.field_order_count ||
                           found->second.texture!=texture->root || found->second.generation!=texture->generations[reference.surface] ||
                           (!reference.long_term && found->second.frame_num!=reference.frame_num_or_long_term_index))
                            throw std::invalid_argument("DXVA reference surface 已失效、被改寫或尚未作為 reference 解碼");
                    }
                    if(!decoder->video_fields->codec || decoder->video_fields->parameter_sets!=packet.parameter_sets){
                        if(!packet.idr)throw std::invalid_argument("硬體解碼必須從 IDR 開始或在 IDR 變更參數集");
                        video::DecoderConfig config;config.parameter_sets=packet.parameter_sets;config.retain_native_frames=true;
                        auto codec=std::make_unique<video::HardwareDecoder>(config);
                        if(!codec->hardware_accelerated())throw std::invalid_argument("解碼 session 沒有使用硬體");
                        decoder->video_fields->codec=std::move(codec);decoder->video_fields->parameter_sets=packet.parameter_sets;++bridge.hardware_sessions;
                    }
                    auto frames=decoder->video_fields->codec->decode(packet.sample,{static_cast<std::int64_t>(decoder->sequence++),30},{1,30},current_view);
                    if(frames.size()!=1 || frames.front().tag!=current_view)throw std::invalid_argument("D3D11 frame 的硬體輸出尚未完成或 tag 不符");
                    auto& frame=frames.front();if(frame.width!=packet.coded_width || frame.height!=packet.coded_height)throw std::invalid_argument("VideoToolbox surface 尺寸不符");
                    // 保留唯讀 VT surface；CopyResource 只共享所有權，Map 才建立 CPU 像素。
                    texture->video_fields->video_frames.at(view->slice)=std::move(frame);texture->pixels.at(view->slice).clear();++texture->generations.at(view->slice);
                    decoder->video_fields->reference_poc.erase(packet.target_surface);
                    if(packet.reference_picture)decoder->video_fields->reference_poc.emplace(packet.target_surface,ReferenceSurface{packet.field_order_count,texture->root,texture->generations.at(view->slice),packet.frame_num});
                    ++bridge.decoded_frames;
                } catch(...) {decoder->video_fields->codec.reset();decoder->video_fields->parameter_sets.clear();decoder->video_fields->reference_poc.clear();release_internal(current_view);throw;}
                release_internal(current_view);
            }
        } else if(symbol.starts_with("VideoProcessor") || symbol.starts_with("CreateVideoProcessor") || symbol.starts_with("GetVideoProcessor") || symbol=="CheckVideoProcessorFormat") {
#include "d3d11_video_processor.inc"
        } else if(symbol=="CopySubresourceRegion" || symbol=="CopyResource") {
            auto context=typed(arg(0),Kind::Context),destination=typed(arg(1),Kind::Texture);
            const bool entire=symbol=="CopyResource";auto source=typed(arg(entire?2:6),Kind::Texture);
            const auto dst_index=entire?0:u32(2),src_index=entire?0:u32(7);
            if(context->device!=source->device || context->device!=destination->device || (entire?(!destination->subresource_maps.empty() || !source->subresource_maps.empty()):(destination->subresource_maps.contains(dst_index) || source->subresource_maps.contains(src_index))) || (!entire && (u32(3) || u32(4) || u32(5) || arg(8))) || destination->texture_desc[0]!=source->texture_desc[0] || destination->texture_desc[1]!=source->texture_desc[1] || dst_index>=destination->pixels.size() || src_index>=source->pixels.size())throw HostCallFault("D3D11 texture copy 僅支援相同尺寸的完整 NV12 subresource");
            if(entire){if(source->pixels.size()!=destination->pixels.size())throw HostCallFault("D3D11 texture array 大小不符");auto pixels=source->pixels;auto frames=source->video_fields->video_frames;destination->pixels=std::move(pixels);destination->video_fields->video_frames=std::move(frames);for(auto& generation:destination->generations)++generation;}
            else {auto pixels=source->pixels[src_index];auto frame=source->video_fields->video_frames[src_index];destination->pixels[dst_index]=std::move(pixels);destination->video_fields->video_frames[dst_index]=std::move(frame);++destination->generations[dst_index];}
        } else if(symbol=="Map") {
            auto context=typed(arg(0),Kind::Context),texture=typed(arg(1),Kind::Texture);memory.check(GuestAddress{arg(5)},x86_?12:16,Access::Write);
            const auto type=u32(3),index=u32(2);const auto access=texture->texture_desc[9];
            const auto usage=texture->texture_desc[7];
            if(context->device!=texture->device || (usage!=2 && usage!=3) || texture->subresource_maps.contains(index) || index>=texture->pixels.size() || (usage==3?(type!=1 && type!=2 && type!=3):type!=4) || (u32(4)&~0x100000U) || ((type==1 || type==3) && !(access&0x20000)) || ((type==2 || type==3) && !(access&0x10000)))result=invalid;
            else {
                const auto size=static_cast<std::size_t>(texture->texture_desc[0])*texture->texture_desc[1]*3/2;
                auto& pixels=texture->pixels[index];
                if(pixels.empty()){
                    std::vector<std::uint8_t> materialized;const auto& frame=texture->video_fields->video_frames[index];
                    if(frame.native){auto source=frame.native->copy_nv12();const auto width=texture->texture_desc[0],height=texture->texture_desc[1];
                        if(frame.width==width && frame.height==height)materialized=std::move(source);
                        else {materialized.resize(size);
                            for(unsigned y=0;y<frame.height;++y)std::copy_n(source.begin()+static_cast<std::ptrdiff_t>(y*frame.width),frame.width,materialized.begin()+static_cast<std::ptrdiff_t>(y*width));
                            for(unsigned y=0;y<frame.height/2;++y)std::copy_n(source.begin()+static_cast<std::ptrdiff_t>((frame.height+y)*frame.width),frame.width,materialized.begin()+static_cast<std::ptrdiff_t>((height+y)*width));
                        }
                    }else materialized.resize(size);
                    pixels=std::move(materialized);
                }
                texture->allocations.reserve(texture->allocations.size()+1);
                const auto pointer=allocate_heap(memory,size);if(!pointer)throw std::bad_alloc{};
                try {memory.write(GuestAddress{pointer},pixels);}catch(...) {(void)free_heap(memory,pointer,state);throw;}
                texture->allocations.push_back(pointer);texture->subresource_maps.emplace(index,Identity::SubresourceMap{pointer,size,type});
                memory.store(GuestAddress{arg(5)},pointer_bits,pointer);memory.store(GuestAddress{arg(5)+pointer_size},32,texture->texture_desc[0]);memory.store(GuestAddress{arg(5)+pointer_size+4},32,size);
            }
        } else if(symbol=="Unmap") {
            auto context=typed(arg(0),Kind::Context),texture=typed(arg(1),Kind::Texture);
            const auto index=u32(2);const auto found=texture->subresource_maps.find(index);
            if(context->device!=texture->device || found==texture->subresource_maps.end())throw HostCallFault("D3D11 Unmap 沒有對應的 Map");
            const auto mapping=found->second;
            if(mapping.type!=1){texture->pixels[index]=read_bytes(memory,mapping.pointer,mapping.size);texture->video_fields->video_frames[index]={};++texture->generations[index];}
            if(!free_heap(memory,mapping.pointer,state))throw HostCallFault("D3D11 Map 記憶體已被客體破壞");
            std::erase(texture->allocations,mapping.pointer);texture->subresource_maps.erase(found);
        } else if(symbol=="Flush" || symbol=="GetContextType" || symbol=="GetContextFlags") {(void)typed(arg(0),Kind::Context);}
        else throw HostCallFault("尚未實作的 D3D11 服務："+std::string(symbol));
        }
    } catch(const std::bad_alloc&){
        const auto gpu=gpu_memory_stats();
        bridge.last_error=std::string(symbol)+"：宿主、客體 heap 或 GPU 配置失敗；live_interfaces="+std::to_string(bridge.objects.size())+
            " gpu_bytes="+std::to_string(gpu.used)+"/"+std::to_string(gpu.limit);
        if(std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS"))std::fprintf(stderr,"[d3d11] %s\n",bridge.last_error.c_str());
        if(symbol=="Enter" || symbol=="CopyResource" || symbol=="CopySubresourceRegion" || symbol=="GetImmediateContext")throw HostCallFault(bridge.last_error);
        result=out_of_memory;
    }
      catch(const texture_image::Error& error){result=error.hresult;bridge.last_error=error.what();}
      catch(const video::VideoCodecError& error){result=failure;bridge.last_error=error.what();}
      catch(const video::DxvaH264Error& error){result=not_supported;bridge.last_error=error.what();}
      // 遠端目標在交付期間消失或暫時不可見時回 DXGI_STATUS_OCCLUDED，允許 Chromium 合成器繼續呈現後續視窗。
      // 本程序明確銷毀的 HWND 已於 Present 入口拒絕，保留 DXGI_ERROR_INVALID_CALL。
      catch(const WindowPresentationFault& error){result=symbol=="Present" || symbol=="Present1"?0x087a0001U:0x887a0001U;bridge.last_error=error.what();record_diagnostic("d3d11_present_fault");set_diagnostic("d3d11_present_fault_last",error.what());if(std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS"))std::fprintf(stderr,"[d3d11] %.*s: %s\n",static_cast<int>(symbol.size()),symbol.data(),error.what());}
      catch(const std::invalid_argument& error){bridge.last_error=error.what();trace_invalid_argument();
        if(void_methods.contains(symbol) && !d3d11_strict_void() && dynamic_cast<const D3D11CallRejected*>(&error)){record_diagnostic("d3d11_rejected_calls");d3d11_note_rejected(symbol,error.what());}
        else if(void_methods.contains(symbol)){
            // 診斷：X64ARM_TRACE_SHADER_FAILURE_DIR=<目錄> 時把繪製／分派的著色器編譯失敗寫成檔案並略過這次呼叫，一輪收集所有失敗的著色器；正常執行仍視為內部錯誤。
            static const char* const failure_dir=std::getenv("X64ARM_TRACE_SHADER_FAILURE_DIR");
            if(!failure_dir || bridge.last_error.find("Metal 著色器編譯失敗")==std::string::npos)throw HostCallFault(bridge.last_error);
            const auto digest=std::hash<std::string>{}(bridge.last_error);
            char name[32];std::snprintf(name,sizeof name,"/%016zx.txt",digest);
            if(auto* out=std::fopen((std::string(failure_dir)+name).c_str(),"wb")){std::fwrite(bridge.last_error.data(),1,bridge.last_error.size(),out);std::fclose(out);}
        }
        result=invalid;}
    if(compile_status)memory.store(GuestAddress{compile_status},32,result);
    if(const D3dxTextureEntry entry(symbol);entry.valid && !arg(entry.pump_arg) && arg(entry.status_arg))
        memory.store(GuestAddress{arg(entry.status_arg)},32,result);
    if(symbol.starts_with("D3DX11") && (result&0x80000000U) && std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS"))
        std::fprintf(stderr,"[d3dx11] %.*s HRESULT=%08x %s\n",static_cast<int>(symbol.size()),symbol.data(),static_cast<unsigned>(result),bridge.last_error.c_str());
    if((result&0x80000000U) && std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS") && symbol=="CreateTexture2D" && arg(1)){
        std::fprintf(stderr,"[d3d11] CreateTexture2D HRESULT=%08x desc=",static_cast<unsigned>(result));
        for(unsigned i=0;i<11;++i)std::fprintf(stderr,"%s%x",i?",":"",static_cast<unsigned>(memory.load(GuestAddress{arg(1)+i*4},32)));
        std::fprintf(stderr," error=%s\n",bridge.last_error.c_str());
    }
    // 診斷：X64ARM_TRACE_GRAPHICS_ERRORS 時列出所有回傳失敗 HRESULT 的 D3D11／DXGI 方法（D3DX11 已於上方列出）。
    static const bool trace_graphics_errors=std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS")!=nullptr;
    if(trace_graphics_errors && (result&0x80000000U) && !symbol.starts_with("D3DX11") && symbol!="CreateTexture2D")
        std::fprintf(stderr,"[d3d11] %.*s HRESULT=%08x %s\n",static_cast<int>(symbol.size()),symbol.data(),static_cast<unsigned>(result),bridge.last_error.c_str());
    static const bool trace_dxgi_state=std::getenv("X64ARM_TRACE_DXGI_STATE")!=nullptr; // 每次 D3D11 呼叫都經過，不重複查環境變數。
    if(trace_dxgi_state && service.family=="internal-d3d11"){
        const bool present=symbol=="Present" || symbol=="Present1";
        const bool change=symbol=="SetFullscreenState" || symbol=="ResizeTarget" || symbol=="ResizeBuffers" || symbol=="EnumOutputs" || symbol=="GetContainingOutput";
        if(present || change){const auto id=object(arg(0)).identity;const auto now=std::chrono::steady_clock::now();
            // 長幀統計：相鄰 Present 間隔超過 50／100 ms 的累計次數與本段（約 5 秒）最大間隔，供操作中量測判讀卡頓
            //（Present 只在協調者執行，以函式內靜態值累計第一個交換鏈以外也無妨，只作診斷）。
            static std::chrono::steady_clock::time_point last_present{};static double window_gap_ms{};static unsigned long long over50{},over100{};
            if(present){
                if(last_present.time_since_epoch().count()){
                    const auto gap=std::chrono::duration<double,std::milli>(now-last_present).count();
                    window_gap_ms=std::max(window_gap_ms,gap);if(gap>50)++over50;if(gap>100)++over100;
                }
                last_present=now;
            }
            if((result&0x80000000U) || change || !id->swap_fields->present_trace.time_since_epoch().count() || now-id->swap_fields->present_trace>=std::chrono::seconds(5)){
                if(present)id->swap_fields->present_trace=now;
                if(present)std::fprintf(stderr,"[dxgi] gaps max_ms=%.1f over50=%llu over100=%llu\n",window_gap_ms,over50,over100);
                if(present)window_gap_ms=0;
                std::fprintf(stderr,"[dxgi] %.*s this=%llx result=%llx a1=%llx a2=%llx frames=%llu fullscreen=%u\n",static_cast<int>(symbol.size()),symbol.data(),static_cast<unsigned long long>(arg(0)),static_cast<unsigned long long>(result),static_cast<unsigned long long>(arg(1)),static_cast<unsigned long long>(arg(2)),static_cast<unsigned long long>(id->frames),id->swap_fields->fullscreen);
                if((result&0x80000000U) && !bridge.last_error.empty())std::fprintf(stderr,"[dxgi] error=%s\n",bridge.last_error.c_str());
            }
        }
    }
    if(finish_adapter && !(result&0x80000000U))finish_adapter();
    if(!layer_releases.empty() || layer_query){
        graphics_lock.unlock();
        return nested_continuation(state,memory,"DXGI 聚合物件",
            [this,service,result,releases=std::move(layer_releases),query=std::move(layer_query),pointer_bits,pointer_size]
            (GuestState& guest,GuestMemory& data)->service_callback::Task<std::optional<std::uint32_t>>{
                auto value=result;
                for(const auto& item:releases){
                    const auto table=data.load(GuestAddress{item.inner},pointer_bits);
                    const auto release_inner=data.load(GuestAddress{table+2*pointer_size},pointer_bits);
                    (void)co_await service_callback::call(release_inner,{item.inner});
                    (void)free_heap(data,item.storage,guest);
                    (void)co_await service_callback::call(resolve("internal-dxgi-layers","DxgiFinishLayerRelease").value,
                        {item.outer,item.internal?1U:0U});
                }
                if(query)value=co_await service_callback::call(query->target,std::move(query->arguments));
                WindowsCall(guest,data,service).return_to(guest,value);
                co_return std::nullopt;
            });
    }
    if(fullscreen_activation && !(result&0x80000000U) && gui_.active!=fullscreen_activation){
        // 與 SetForegroundWindow 相同的啟用流程（WM_NCACTIVATE／WM_ACTIVATE 回呼）；只限位於輸入桌面的頂層視窗。
        // 呼叫者通常是渲染執行緒而非視窗執行緒，不套用 SetActiveWindow 的同輸入佇列限制。
        const auto window=gui_.windows.find(fullscreen_activation);
        if(window!=gui_.windows.end() && !window->second.parent && window->second.desktop_object==gui_.input_desktop){
            auto callbacks=activate_gui_window(fullscreen_activation);
            if(!callbacks.empty()){start_callbacks(state,memory,std::move(callbacks),Continuation::Return,result);return std::nullopt;}
        }
    }
    original_arg.return_to(state,result);if(float_result)guest_float_result(state,x86_,*float_result);return std::nullopt;
}
}
