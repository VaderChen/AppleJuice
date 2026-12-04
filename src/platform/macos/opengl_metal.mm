#include "../../services/adapter_multisampling.hpp"
#include "metal_shared_frame.hpp"
#include "metal_command_encoder.hpp"
#include "metal_gpu_counter.hpp"
#include "metal_clock_calibration.hpp"
#include "metal_frame_timing.hpp"
#include "metal_kmt_arrivals.hpp"
#include "kmt_fence_log.hpp"
#include "x64arm/gpu_virtual_mapping.hpp"
#include "metal_stencil.hpp"
#include "metal_gl_shared_names.hpp"
#include "packed_float.hpp"
#include "x64arm/glsl.hpp"
#include "fixed_metal_library.hpp"
#include "opengl_lighting.hpp"
#include "resource_usage.hpp"
#include "x64arm/windows_opengl.hpp"
#include "x64arm/gpu_memory.hpp"
#include "x64arm/kmt_command_context.hpp"
#include "x64arm/bounded_cache.hpp"
#include "x64arm/resource_cache.hpp"
#include <CommonCrypto/CommonDigest.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <IOKit/IOKitLib.h>
#include "x64arm/graphics_index_range.hpp"
#include "x64arm/shared_wake.hpp"
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <MetalFX/MetalFX.h>
#import <VideoToolbox/VideoToolbox.h>
#import <CoreVideo/CoreVideo.h>
#import <CoreMedia/CoreMedia.h>
#include "../../services/graphics_view_flags.hpp"
#include "../../services/d3d12_geometry_stream.hpp"
#include "../../services/shader_memory_cache.hpp"
#import <QuartzCore/CAMetalLayer.h>
#import <QuartzCore/CATransaction.h>
#include "application.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <set>
#include <map>
#include <optional>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <tuple>
#include <deque>
#include <chrono>
#include <cstdlib>
#include <regex>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <fstream>
#include <filesystem>
#include <unistd.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <sstream>
#include <hlslcc.h>
#include <stdexcept>

namespace x64arm { namespace {
using namespace metal_gl;
// 呈現與繪圖提交同為互動工作；std::thread 預設的一般 QoS 在宿主有其他工作時容易錯過螢幕更新。
// 只在執行緒建立時設定，不在逐幀路徑反覆切換。0 保留同成品的診斷對照。
void metal_present_thread_start(const char* name){
    (void)pthread_setname_np(name);
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_PRESENT_QOS");return !value || std::string_view(value)!="0";}();
    if(enabled)(void)pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
}
// 診斷可縮小或停用快取，不能放大正式上限。計帳涵蓋索引與鍵，Metal 私有配置由筆數限制。
std::size_t metal_cache_entries(const char* name,std::size_t limit){
    const auto* text=std::getenv(name);if(!text || !*text)return limit;
    std::size_t value{};const auto end=text+std::strlen(text);const auto parsed=std::from_chars(text,end,value);
    return parsed.ec==std::errc{} && parsed.ptr==end?std::min(value,limit):limit;
}
Matrix identity(){Matrix m{};m[0]=m[5]=m[10]=m[15]=1;return m;}
// glEnable／glDisable／glIsEnabled／glGet* 共用的可切換能力：ALPHA_TEST、DEPTH_TEST、BLEND、SCISSOR_TEST、TEXTURE_2D、CULL_FACE、
// STENCIL_TEST、RESCALE_NORMAL、POLYGON_OFFSET_*、光照相關，以及 GL_AUTO_NORMAL 與 GL_MAP1_*／GL_MAP2_* 求值器開關（由 GLU NURBS 與求值器讀取）。
bool toggle_cap(unsigned cap){
    // GL_DITHER（1.1）與 GL_MULTISAMPLE（1.3）初值為啟用；Metal 不做抖動、多重取樣目標固定以多重取樣光柵化，狀態保存供查詢與堆疊還原。
    return cap==0xb71 || cap==0xb90 || cap==0xbc0 || cap==0xbe2 || cap==0xc11 || cap==0xde1 || cap==0xde0 || cap==0xb44 || cap==0xb60 || cap==0x8037 || cap==0x2a01 || cap==0x2a02 || cap==0xbd0 || cap==0x809d ||
        lighting_cap(cap) || (cap>=0xc60 && cap<=0xc63) || cap==0xb24 || cap==0xb42 || cap==0xbf1 || cap==0xbf2 || cap==0xd80 || (cap>=0xd90 && cap<=0xd98) || (cap>=0xdb0 && cap<=0xdb8);
}
Matrix multiply(const Matrix& a,const Matrix& b){Matrix m{};for(unsigned c=0;c<4;++c)for(unsigned r=0;r<4;++r)for(unsigned k=0;k<4;++k)m[c*4+r]+=a[k*4+r]*b[c*4+k];return m;}
struct Vertex {Vec position{},color{},texcoord{},normal{},ambient{},diffuse{},specular{},emission{},shininess{};};
static_assert(sizeof(Vertex)==9*16);
struct Fog {Vec color{};float density{1},start{},end{1},index{};unsigned mode{0x800};};

struct Texture {bool created{};id<MTLTexture> native;std::shared_ptr<GpuMemoryReservation> lease;unsigned min{0x2702},mag{0x2601},s{0x2901},t{0x2901},anisotropy{1},max_level{1000};std::map<unsigned,unsigned> formats;
    // GL_TEXTURE_PRIORITY 只是常駐提示；邊框色保存與查詢，Metal 取樣器僅有固定邊框色。
    float priority{1};std::array<float,4> border{};
    // GL 1.2～1.4 的細節層級、比較取樣與自動 mipmap 參數：LOD 範圍與基底層級套到取樣器的 LOD 夾限，LOD 偏移套到 lodBias（macOS 26 起），
    // 比較模式為 COMPARE_REF_TO_TEXTURE 時套用比較函式；GENERATE_MIPMAP 在第 0 層更新後重建其他層。
    float lod_bias{},min_lod{-1000},max_lod{1000};unsigned base_level{},compare_mode{},compare_func{0x203},depth_mode{0x1909};bool generate_mipmap{};
    // 第一次綁定的目標（GL_TEXTURE_1D 0x0DE0／GL_TEXTURE_2D 0x0DE1）；之後綁到其他目標為 INVALID_OPERATION。1D 以高度 1 的 Metal 2D 貼圖保存。
    unsigned target{};};
// GL_TEXTURE_BASE_LEVEL／MIN_LOD／MAX_LOD／MAX_LEVEL／LOD_BIAS 與比較模式套到 Metal 取樣器（固定與可程式化管線共用）。
// Metal 的 LOD 以第 0 層為起點：基底層級併入下限，上限不超過 MAX_LEVEL；LOD 偏移從 macOS 26 起才有取樣器欄位。
inline void gl_sampler_detail(MTLSamplerDescriptor* sampler,const Texture& t){
    const float base=static_cast<float>(t.base_level);
    sampler.lodMinClamp=std::max(sampler.lodMinClamp,std::max(0.F,base+t.min_lod));
    sampler.lodMaxClamp=std::max(sampler.lodMinClamp,std::min({sampler.lodMaxClamp,base+t.max_lod,static_cast<float>(t.max_level)}));
    if(t.compare_mode==0x884e)sampler.compareFunction=static_cast<MTLCompareFunction>(t.compare_func-0x200);
    if(@available(macOS 26.0,*))sampler.lodBias=t.lod_bias;
}
struct TextureEnvironment {unsigned mode{};Vec color{};};
struct GlStencil {unsigned function{0x207},reference{},read_mask{UINT32_MAX},write_mask{UINT32_MAX},fail{0x1e00},depth_fail{0x1e00},pass{0x1e00},clear{};};
// glPixelTransfer（GL_PIXEL_MODE_BIT）：色彩與深度的縮放／偏移、索引位移與 MAP_COLOR／MAP_STENCIL。
struct PixelTransferState {std::array<float,4> scale{1,1,1,1},bias{};float depth_scale{1},depth_bias{};int index_shift{},index_offset{};bool map_color{},map_stencil{};};
// glTexGen 的單一座標：模式、物件平面與已換到眼座標的平面。
struct TexGen {unsigned mode{0x2400};std::array<double,4> object{},eye{};};
struct State {
    Vec color{1,1,1,1},texcoord{0,0,0,1},normal{0,0,1,0},clear{};
    std::array<Light,8> lights=default_lights();std::array<Material,2> materials;
    Fog fog;unsigned fog_hint{0x1100},perspective_hint{0x1100};
    GlStencil stencil;PixelTransferState transfer;
    // glClearAccum（GL_ACCUM_BUFFER_BIT）與 glLogicOp（GL_COLOR_BUFFER_BIT）。
    Vec accum_clear{};unsigned logic_op{0x1503};
    std::array<double,2> depth_range{0,1};double depth_clear{1};bool depth_write{true};
    std::array<float,2> polygon_offset{};
    // glColorMask 位元依 R、G、B、A；線寬依 ALIASED_LINE_WIDTH_RANGE=[1,1] 柵格化，但保留查詢值。
    unsigned color_mask{15},index_mask{UINT32_MAX};float line_width{1},point_size{1};std::array<float,2> pixel_zoom{1,1};unsigned render_mode{0x1c00};
    unsigned texture_color_op{4},texture_alpha_op{4},texture_arguments{0x80000000U|2U|(1U<<6)|(2U<<12)|(1U<<18)};
    bool texture_combine_enabled{};
    std::array<TextureEnvironment,32> environments{};unsigned alpha_func{0x207};float alpha_ref{};
    unsigned cull_face{0x405},front_face{0x901};
    unsigned depth_func{0x201},blend_src{1},blend_dst{},binding{},matrix_mode{0x1700},draw_buffer{0x405},read_buffer{0x405};
    std::array<int,4> viewport{},scissor{};
    std::set<unsigned> enabled{0xbd0,0x809d};
    // RGBA 像素格式下索引與邊旗標只保存、查詢與還原；光柵位置依模型視圖、投影與視埠換算成視窗座標。
    double current_index{1},clear_index{},raster_index{1},raster_distance{};bool edge_flag{true},raster_valid{true};
    Vec raster_position{0,0,0,1},raster_color{1,1,1,1},raster_texcoord{0,0,0,1};
    unsigned list_base{};
    // GL_TEXTURE_1D 的綁定；名稱 0 對應 MetalGl::texture_1d_default 槽，與 2D 的預設貼圖分開。
    unsigned binding_1d{};
    Vec light_model_ambient{.2F,.2F,.2F,1};bool light_model_local{},light_model_two_side{};unsigned light_model_color_control{0x81f9};
    unsigned color_material_face{0x408},color_material_mode{0x1602};
    // glMapGrid1／2：{分段數,起點,終點}、{u 分段,u1,u2,v 分段,v1,v2}。
    std::array<double,3> grid1{1,0,1};std::array<double,6> grid2{1,0,1,1,0,1};
    // glTexGen：S、T 的預設平面為 (1,0,0,0)、(0,1,0,0)；texgen_mask 快取 GL_TEXTURE_GEN_S～Q（0x0C60～0x0C63）的啟用位元，vertex() 只檢查這個值。
    std::array<TexGen,4> texgen{{{0x2400,{1,0,0,0},{1,0,0,0}},{0x2400,{0,1,0,0},{0,1,0,0}},{},{}}};unsigned texgen_mask{};
    // glClipPlane：GL_CLIP_PLANE0～7 的眼座標平面（GL_TRANSFORM_BIT）。
    std::array<std::array<double,4>,8> clip_planes{};
    // glLineStipple（GL_LINE_BIT）與 glPolygonStipple（GL_POLYGON_STIPPLE_BIT）：預設全部繪製。
    unsigned line_stipple_factor{1},line_stipple_pattern{0xffff};std::array<std::uint32_t,32> polygon_stipple=[]{std::array<std::uint32_t,32> rows{};rows.fill(UINT32_MAX);return rows;}();
};
struct Command {GlOperation op;std::vector<std::uint64_t> args;std::vector<std::uint8_t> data;};
struct Array {int size{};unsigned type{};std::vector<std::uint8_t> bytes;bool enabled{};};
struct ViewUse {unsigned count{};CALayer* original;bool wanted{};};
std::map<void*,ViewUse> metal_view_users;
// 命令緩衝只是被別處的 GPU 錯誤復原波及（IOGPU InnocentVictim：其他程序或佇列的命令故障，系統重設 GPU 時丟棄了在途批次），
// 自己沒有故障的 encoder：裝置仍可用，只遺失這一批的結果（等同一幀內容未定義），不中止客體。
// 10 秒內超過 16 次視為持續性故障，仍交回呼叫端報錯。
static bool metal_innocent_victim(id<MTLCommandBuffer> command){
    if(command.status!=MTLCommandBufferStatusError || !command.error)return false;
    NSString* text=command.error.localizedDescription;
    if(!text || !([text containsString:@"InnocentVictim"] || [text containsString:@"victim of GPU error/recovery"]))return false;
    if(NSArray* encoders=command.error.userInfo[MTLCommandBufferEncoderInfoErrorKey])
        for(id<MTLCommandBufferEncoderInfo> info in encoders)if(info.errorState==MTLCommandEncoderErrorStateFaulted)return false;
    static std::mutex mutex;static std::deque<std::chrono::steady_clock::time_point> recent;
    const std::lock_guard lock(mutex);const auto now=std::chrono::steady_clock::now();
    while(!recent.empty() && now-recent.front()>std::chrono::seconds(10))recent.pop_front();
    if(recent.size()>=16)return false;
    recent.push_back(now);
    std::fprintf(stderr,"[metal-innocent-victim] 丟棄被 GPU 錯誤復原波及的命令緩衝 %s：%s\n",command.label?command.label.UTF8String:"?",text.UTF8String);
    return true;
}
std::uint64_t metal_stall_threshold_us();
// 與既有長幀紀錄共用門檻；只在診斷時量 CPU，區分實際工作與等待。
class MetalStallScope {
    const char* name_;std::uint64_t shader_,ticket_,started_{},cpu_{};unsigned stage_;
    static std::uint64_t cpu_now(){timespec value{};return clock_gettime(CLOCK_THREAD_CPUTIME_ID,&value)==0?
        static_cast<std::uint64_t>(value.tv_sec)*1000000000+static_cast<std::uint64_t>(value.tv_nsec):0;}
public:
    explicit MetalStallScope(const char* name,std::uint64_t shader=0,unsigned stage=UINT32_MAX,std::uint64_t ticket=0):name_(name),shader_(shader),ticket_(ticket),stage_(stage){
        if(metal_stall_threshold_us()){cpu_=cpu_now();started_=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);}}
    ~MetalStallScope(){finish();}
    void finish(){
        if(!started_)return;
        const auto elapsed=clock_gettime_nsec_np(CLOCK_UPTIME_RAW)-started_;
        started_=0;
        if(elapsed/1000<metal_stall_threshold_us())return;
        const auto cpu=cpu_now();const auto now=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        std::fprintf(stderr,"slow_service pid=%d thread=0 host_thread=%llu shader=%llu ticket=0x%llx stage=%u cpu_us=%llu duration_us=%llu end_unix_us=%lld name=stall:%s\n",
            static_cast<int>(::getpid()),static_cast<unsigned long long>(std::hash<std::thread::id>{}(std::this_thread::get_id())),
            static_cast<unsigned long long>(shader_),static_cast<unsigned long long>(ticket_),stage_,static_cast<unsigned long long>(cpu_ && cpu>=cpu_?(cpu-cpu_)/1000:0),
            static_cast<unsigned long long>(elapsed/1000),static_cast<long long>(now),name_);
    }
};
#include "metal_library_cache.inc"
#include "metal_programmable_types.inc"
static std::uint32_t metal_batch_limit();
id<MTLTexture> metal_shader_texture(const GraphicsView&);

#include "metal_gl_program_types.inc"
#include "metal_immediate_present.inc"
#include "metal_frame_interpolation.inc"
#include "metal_interpolation_present.inc"
// 長幀診斷：X64ARM_TRACE_STALLS=<毫秒門檻>（未設定時關閉）時，編碼端單一工作與單一命令緩衝的 GPU 時間超過門檻就輸出一行，
// 格式與 slow_service 相同（end_unix_us 為輸出時刻），可和 Present 時間對照。
std::uint64_t metal_stall_threshold_us(){static const std::uint64_t value=[]()->std::uint64_t{const auto* text=std::getenv("X64ARM_TRACE_STALLS");
    return text?std::max<std::uint64_t>(1,std::strtoull(text,nullptr,10))*1000:0;}();return value;}
void metal_stall_note(const char* name,std::uint64_t duration_us,const char* operation=nullptr){
    if(!metal_stall_threshold_us() || duration_us<metal_stall_threshold_us())return;
    const auto now=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::fprintf(stderr,"slow_service pid=%d thread=0 duration_us=%llu end_unix_us=%lld operation=%s name=stall:%s\n",static_cast<int>(::getpid()),
        static_cast<unsigned long long>(duration_us),static_cast<long long>(now),operation?operation:"none",name);
}
#include "metal_command_thread.inc"
class MetalGl final:public NativeOpenGlContext {
    MetalSharedFrame exported_frame_;
    id<MTLDevice> device_;id<MTLCommandQueue> queue_;id<MTLLibrary> library_;
    id<MTLTexture> color_,front_,depth_;id<MTLCommandBuffer> commands_;
    // 2 倍放大（X64ARM_PRESENT_UPSCALE=2）：呈現時以 MetalFX 空間放大把 color_ 放大到顯示表面的大小。
    // 放大器不可用（macOS 13 以前或裝置不支援）時 present_scale_ 維持 1，由系統依視圖大小縮放。
    id present_scaler_=nil;id<MTLTexture> present_upscaled_=nil,present_upscaled_generated_=nil;unsigned present_scale_=1;
    // 畫面內插（見 metal_frame_interpolation.inc）：graphics_present 取得生成畫面後交給 swap 先行呈現。尺寸改變時重建。
    std::unique_ptr<MetalFrameInterpolation> interpolation_;std::atomic<bool> interpolation_active_{false};bool interpolation_tried_=false;
    // 程式不要求垂直同步（呈現間隔 0）而兩組呈現快照都還在送出時，這一張不交給內插器也不送出（見 interpolation_skip）。
    bool interpolation_drop_=false;
    bool interpolation_skip(){
        // 內插把真實幀率壓在更新率的一半；讀取畫面這類以數百 FPS 空轉、進度逐幀推進的階段會被拖慢數倍
        //（FINAL FANTASY VII REBIRTH 讀檔 107 → 459 秒）。程式自己不等垂直同步時，來不及送出的畫面直接略過，程式不被擋住；
        // 幀率低於更新率一半的一般場景永遠有空的快照，行為不變。X64ARM_PRESENT_INTERPOLATION_DROP=0 恢復一律等待。
        static const bool enabled=[] {const char* text=std::getenv("X64ARM_PRESENT_INTERPOLATION_DROP");return !text || std::string_view(text)!="0";}();
        return enabled && interval_==0 && interpolation_ && interpolation_presenter_ && !interpolation_presenter_->ready();
    }
    bool interpolation_fed_=false; // 交換鏈呈現（graphics_present）已把這張畫面交給內插器；直接呼叫 swap 的 D3D9／OpenGL 由 swap 自己交付。 // interpolation_active_：這個表面已建立內插器（才強制垂直同步、每幀取兩個 drawable）。
    id<MTLTexture> interpolated_=nil;static inline std::atomic<std::uint64_t> interpolated_frames_{0},interpolation_missed_{0};
    CFTimeInterval present_last_=0,present_interval_=0;
    // 遊戲自己的升頻（XeSS／FSR）啟用時停用內建的補幀與 2 倍放大：drawable 回到交換鏈尺寸（由系統縮放到視窗大小），
    // 補幀器拆除；遊戲銷毀升頻情境後重建。只在狀態改變時處理，先送出並等待在途工作，避免與呈現執行緒的快照交錯。
    bool external_upscaler_=false;
    void sync_external_upscaler(){
        const bool external=game_upscaler_active();if(external==external_upscaler_)return;
        flush(true);finish_immediate_present();external_upscaler_=external;present_scaler_reset(width_,height_);
        if(layer_){layer_.drawableSize=CGSizeMake(width_*present_scale_,height_*present_scale_);layer_.displaySyncEnabled=interval_!=0;}
        std::fprintf(stderr,"[present] 遊戲升頻%s：內建補幀與 2 倍放大%s\n",external?"啟用":"關閉",external?"停用":"恢復");
    }
    void present_scaler_reset(unsigned w,unsigned h){
        present_scaler_=nil;present_upscaled_=nil;present_upscaled_generated_=nil;present_scale_=1;
        interpolation_presenter_.reset();present_queue_active_.store(false,std::memory_order_release);interpolation_.reset();interpolation_active_.store(false,std::memory_order_release);interpolation_tried_=false;interpolated_=nil;present_last_=0;present_interval_=0;
        const auto scale=external_upscaler_?1U:native_present_upscale();if(scale<2)return;
        if(@available(macOS 13.0,*)){
            if(![MTLFXSpatialScalerDescriptor supportsDevice:device_])return;
            auto descriptor=[MTLFXSpatialScalerDescriptor new];descriptor.inputWidth=w;descriptor.inputHeight=h;descriptor.outputWidth=w*scale;descriptor.outputHeight=h*scale;
            descriptor.colorTextureFormat=MTLPixelFormatBGRA8Unorm;descriptor.outputTextureFormat=MTLPixelFormatBGRA8Unorm;
            descriptor.colorProcessingMode=MTLFXSpatialScalerColorProcessingModePerceptual;
            id<MTLFXSpatialScaler> scaler=[descriptor newSpatialScalerWithDevice:device_];if(!scaler)return;
            auto target=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w*scale height:h*scale mipmapped:NO];
            target.storageMode=MTLStorageModePrivate;target.usage=scaler.outputTextureUsage|MTLTextureUsageShaderRead;
            auto output=[device_ newTextureWithDescriptor:target],generated=[device_ newTextureWithDescriptor:target];if(!output || !generated)return;
            present_scaler_=scaler;present_upscaled_=output;present_upscaled_generated_=generated;present_scale_=scale;
        }
    }
    bool commands_gpu_work_{};
    id<MTLEvent> handoff_event_;std::uint64_t handoff_value_{};
    NSView* view_{};CAMetalLayer* layer_{};
    std::unique_ptr<MetalImmediatePresenter> immediate_presenter_;
    std::unique_ptr<MetalInterpolationPresenter> interpolation_presenter_; // 畫面內插或垂直同步時的呈現執行緒（見 metal_interpolation_present.inc）。
    std::atomic<bool> present_queue_active_{false}; // 呈現執行緒存在（供其他執行緒的就緒查詢讀取）。
    bool immediate_unavailable_{};
    static bool immediate_present_enabled(){static const bool enabled=[] {const auto* value=std::getenv("X64ARM_METAL_IMMEDIATE_PRESENT");return !value || std::string_view(value)=="1";}();return enabled;}
    static bool upscaled_immediate_present() noexcept {static const bool enabled=[]{const char* value=std::getenv("X64ARM_METAL_UPSCALE_IMMEDIATE");return !value || std::string_view(value)!="0";}();return enabled;}
    void finish_immediate_present(){interpolation_presenter_.reset();present_queue_active_.store(false,std::memory_order_release);if(immediate_presenter_){immediate_presenter_->finish();immediate_presenter_->report();immediate_presenter_.reset();}}
    std::shared_ptr<GpuMemoryReservation> surface_;
    std::vector<std::shared_ptr<GpuMemoryReservation>> pending_leases_;
    // 固定與可程式化 OpenGL 共用 context 配額，不隨 program 數目相乘。
    BoundedCache<id<MTLRenderPipelineState>> gl_pipelines_{2U<<20,metal_cache_entries("X64ARM_METAL_GL_PIPELINE_CACHE_ENTRIES",512)};
    bool fixed_targets_set_{};GraphicsView fixed_color_,fixed_depth_,fixed_texture_;std::shared_ptr<GraphicsSampler> fixed_sampler_;
    std::array<std::uint32_t,12> fixed_stencil_{};
    std::shared_ptr<GraphicsResource> fixed_visibility_;std::uint32_t fixed_visibility_offset_{};
    GlSharedNames<Texture,true> textures_;
    struct TextureLevelInfo {unsigned width{},height{},format{};std::array<unsigned,4> bits{};unsigned depth{};};
    std::map<unsigned,TextureLevelInfo> proxy_levels_;
    void texture_level(GlOperation,std::span<const std::uint64_t>,std::span<std::uint8_t>);
    MetalPendingObjects graphics_pending_;
    // 診斷（X64ARM_METAL_LABELS）：本批次編碼過的命令；GPU 不完成時列出，間接命令另讀出參數（GPU 端可能才寫入）。
    struct HangBinding {std::string tag;id<MTLBuffer> buffer;std::uint64_t first{},count{};unsigned format{};};
    struct HangLabel {std::string name;id<MTLBuffer> buffer;std::uint64_t offset{};unsigned words{};std::vector<HangBinding> bindings{};std::uint64_t vertices{};};
    // GPU 剖析的階段時間戳：頂點（分箱）與片段各自的起訖，只在剖析模式配置。
    id<MTLCounterSampleBuffer> hang_samples_;
    id<MTLCounterSampleBuffer> gpu_profile_samples(unsigned count=4){
        static id<MTLCounterSet> counters=nil;static bool checked=false;
        if(!checked){checked=true;if([device_ supportsCounterSampling:MTLCounterSamplingPointAtStageBoundary])for(id<MTLCounterSet> set in device_.counterSets)if([set.name isEqualToString:MTLCommonCounterSetTimestamp])counters=set;}
        if(!counters)return nil;
        auto descriptor=[MTLCounterSampleBufferDescriptor new];descriptor.counterSet=counters;descriptor.sampleCount=count;descriptor.storageMode=MTLStorageModeShared;
        NSError* error=nil;return [device_ newCounterSampleBufferWithDescriptor:descriptor error:&error];
    }
    // 非同步剖析（metal_gpu_profile_async）：每個命令緩衝一個時間戳緩衝，encoder 依建立順序各取一段索引（繪製 4 個：頂點起訖、片段起訖；
    // 運算 2 個：encoder 起訖）。label 是 encoder 建立時 hang_labels_ 的位置，標籤區間到下一段為止。
    double commands_begin_{};
    static std::FILE* metal_timeline(){static std::FILE* const file=[]()->std::FILE* {const auto* path=std::getenv("X64ARM_METAL_TIMELINE");if(!path)return nullptr;auto* opened=std::fopen(path,"w");if(opened)std::setvbuf(opened,nullptr,_IOLBF,0);return opened;}();return file;}
    struct ProfileSegment {std::size_t label{};unsigned base{};bool compute{};};
    static constexpr unsigned kProfileSamples=2048;
    id<MTLCounterSampleBuffer> profile_buffer_;unsigned profile_used_{};std::vector<ProfileSegment> profile_segments_;
    std::optional<unsigned> profile_reserve(bool compute){
        if(!metal_gpu_profile_async())return std::nullopt;
        const unsigned count=compute?2U:4U;
        if(!profile_buffer_){profile_buffer_=gpu_profile_samples(kProfileSamples);profile_used_=0;}
        if(!profile_buffer_ || profile_used_+count>kProfileSamples)return std::nullopt;
        const auto base=profile_used_;profile_used_+=count;profile_segments_.push_back({hang_labels_.size(),base,compute});return base;
    }
    // GPU 剖析的鍵：第一個標籤（去掉 dispatch 群組數），加上 draw 次數級距與第一個 draw 的著色器。
    static std::string metal_gpu_profile_key(const std::vector<HangLabel>& labels){
        if(labels.empty())return {};
        std::string key=labels.front().name;
        if(key.rfind("cs ",0)==0){if(const auto last=key.rfind(' ');last>2)key.resize(last);return key;}
        unsigned draws=0;const std::string* first_draw=nullptr;
        for(const auto& label:labels)if(label.name.rfind("draw",0)==0 || label.name=="indirect-draw"){if(!draws)first_draw=&label.name;++draws;}
        if(!draws)return key;
        if(key.rfind("pass",0)!=0)key="pass ?";
        if(draws<=2 && first_draw)return key+" "+*first_draw;
        unsigned bucket=4;while(bucket<draws)bucket*=4;
        return key+" draws<="+std::to_string(bucket);
    }
    struct Flight {id<MTLCommandBuffer> command;std::vector<std::shared_ptr<GpuMemoryReservation>> leases;MetalPendingObjects objects;std::vector<Texture> textures;std::shared_ptr<std::atomic<bool>> done;std::shared_ptr<MetalFenceRelays> relays;std::vector<HangLabel> labels;};
    std::deque<Flight> flights_;
    std::vector<HangLabel> hang_labels_;
    void hang_note(const std::string& name,id<MTLBuffer> buffer=nil,std::uint64_t offset=0,unsigned words=0){hang_labels_.push_back({name,buffer,offset,words});}
    static std::string hang_describe(const HangLabel& label){
        auto text=label.name;
        if(label.buffer && label.buffer.contents && label.offset+label.words*4<=label.buffer.length){
            const auto* values=reinterpret_cast<const std::uint32_t*>(static_cast<const std::uint8_t*>(label.buffer.contents)+label.offset);
            text+=" args=";for(unsigned i=0;i<label.words;++i)text+=(i?",":"")+std::to_string(values[i]);
        }else if(label.buffer)text+=" args=private";
        for(const auto& binding:label.bindings){
            text+=" {"+binding.tag+" fmt"+std::to_string(binding.format)+" len"+std::to_string(binding.buffer.length)+" first"+std::to_string(binding.first)+" count"+std::to_string(binding.count);
            if(binding.buffer.contents){
                const auto end=std::min<std::uint64_t>(binding.buffer.length,binding.count?binding.first+binding.count:binding.buffer.length);
                const auto* bytes=static_cast<const std::uint8_t*>(binding.buffer.contents);std::uint32_t top=0;std::uint64_t nonzero=0;
                for(auto at=binding.first;at+4<=end;at+=4){std::uint32_t value;std::memcpy(&value,bytes+at,4);top=std::max(top,value);nonzero+=value!=0;}
                text+=" umax"+std::to_string(top)+" nz"+std::to_string(nonzero)+" head";
                for(auto at=binding.first;at+4<=end && at<binding.first+48;at+=4){std::uint32_t value;std::memcpy(&value,bytes+at,4);text+=","+std::to_string(value);}
            }
            text+="}";
        }
        return text;
    }
    // glDeleteTextures 後仍可能被已編碼／在途命令引用的紋理（連同 GPU 額度）：送出時掛到該批次，批次完成才釋放，
    // 不必為刪除整個同步等 GPU（D3D9 每次把第 0 層貼圖設為 NULL 都會刪除名稱 1）。X64ARM_METAL_DELETE_SYNC=1 恢復同步。
    std::vector<Texture> retired_textures_;
    std::size_t flight_limit_{3},flight_peak_{};bool flight_explicit_{};
    std::uint64_t wait_count_{},wait_ns_{},resource_wait_count_{};
    std::uint64_t constant_upload_skips_{},constant_upload_saved_bytes_{};
    // 鍵為數百位元組的二進位欄位串接；有序 map 每次查找要做十幾次長字串比較，改為雜湊。
    std::unordered_map<std::string,id<MTLRenderPipelineState>> graphics_pipelines_;
    std::unordered_map<MetalFastPipelineKey,MetalFastPipeline,MetalFastPipelineHash> fast_pipelines_;
    std::deque<std::string> graphics_pipeline_order_;
    std::deque<MetalFastPipelineKey> fast_pipeline_order_;
    std::unordered_map<std::uint64_t,MetalPipelineInputs> pipeline_inputs_;
    const MetalPipelineInputs* pipeline_inputs(const GraphicsDraw&);
    std::shared_ptr<MetalBufferPool> discard_pool_{std::make_shared<MetalBufferPool>()};
    std::shared_ptr<MetalBufferPool> geometry_private_pool_{std::make_shared<MetalBufferPool>(std::size_t{256}<<20)},geometry_shared_pool_{std::make_shared<MetalBufferPool>(std::size_t{256}<<20)};std::uint64_t discard_in_place_{},discard_staged_{};std::atomic<std::uint64_t> discard_stage_hits_{},discard_stage_misses_{},discard_alias_{};
    MetalTimestampPool timestamp_pool_;
    // UAV 清除的來源緩衝（見 metal_unordered_clear.inc）。
    struct ClearSource {std::array<std::uint8_t,16> pattern{};unsigned size{};id<MTLBuffer> buffer;std::uint64_t used{};};
    std::vector<ClearSource> clear_sources_;std::uint64_t clear_source_clock_{};
    id<MTLBuffer> metal_clear_source(const std::array<std::uint8_t,16>&,unsigned,std::size_t);
    std::shared_ptr<std::atomic<bool>> commands_done_;
    std::shared_ptr<MetalFenceRelays> commands_relays_;
    #include "metal_state_cache.inc"
    std::map<std::array<unsigned,4>,std::shared_ptr<GraphicsResource>> discard_depth_;
    // 未綁定頂點緩衝的替代：4 KiB 全零緩衝（D3D 規範讀未綁定的頂點緩衝得到 0）。
    std::shared_ptr<GraphicsResource> zero_vertices_;
    std::map<std::string,std::shared_ptr<MetalGeometryPipeline>> geometry_pipelines_;
    // GS 的 mesh 路徑：依（併入的 VS 序號或 0、GS 序號）快取 object／mesh 函式（nullptr 表示不適用或建立失敗，改走 compute 展開）。
    std::map<std::pair<std::uint64_t,std::uint64_t>,std::shared_ptr<const MetalGeometryMesh>> geometry_meshes_;int mesh_supported_{-1};
    std::map<std::string,id<MTLComputePipelineState>> stream_copy_pipelines_;
    std::uint64_t stream_gpu_draws_{},stream_gpu_bytes_{},geometry_mesh_draws_{};
    id<MTLComputePipelineState> indirect_count_pipeline_{};std::uint64_t indirect_count_masks_{},indirect_count_batches_{};
    id<MTLComputePipelineState> occlusion_resolve_pipeline_{};bool occlusion_resolve_failed_{};
    std::map<std::string,std::shared_ptr<MetalTessellationPipeline>> tessellation_pipelines_;
    bool reduction_pipelines_flushed_{}; // MIN／MAX 模擬旗標翻轉後已清除管線快取。
    std::map<std::string,std::string> tessellation_failures_;
    // MetalFX 時間性升頻器：每個呼叫端歷史編號一個，格式或尺寸改變時重建（歷史隨之清空）。
    struct TemporalScaler {std::string key;id scaler;std::array<id<MTLTexture>,4> staging{};};
    std::map<std::uint64_t,TemporalScaler> temporal_scalers_;
    std::atomic<std::uint64_t> shader_serial_{}; // 背景編譯與協調者都會配發
    // 背景著色器編譯（X64ARM_SHADER_ASYNC）：序列佇列逐一轉譯與編譯後放進下方快取；工作表以票號（內容雜湊）登記進行中的工作，
    // 失敗的內容改由同步路徑重做以回報原錯誤。shader_compile_mutex_ 序列化所有轉譯（HLSLcc／SPIR-V），快取命中不取。
    std::recursive_mutex shader_compile_mutex_;
    std::mutex shader_jobs_mutex_;
    std::unordered_map<std::uint64_t,std::shared_ptr<SharedWake>> shader_jobs_;
    std::unordered_set<std::uint64_t> shader_failed_;
    dispatch_queue_t shader_queue_{};
    // 著色器依內容共用（D3D9 legacy、D3D10／11 HLSLcc、D3D12 DXIL 同一入口）：命中時回傳同一物件，轉譯與 Metal 編譯
    // 只做一次，render pipeline 快取（以 serial 為鍵）也能跨 PSO 重用。之後會修改物件的呼叫端改用 graphics_shader_private。
    std::mutex shader_cache_mutex_;std::unordered_map<std::uint64_t,std::vector<std::shared_ptr<MetalShader>>> shader_cache_;std::deque<std::uint64_t> shader_cache_order_;
    std::shared_ptr<GraphicsShader> graphics_shader_create(std::uint32_t,std::span<const std::uint8_t>,std::uint32_t shadow_samplers=0,std::span<const GraphicsStaticSampler> statics={});
    // 靜態取樣器變體（graphics_shader_static_samplers）：鍵為內容雜湊混入靜態取樣器內容，受 shader_cache_mutex_ 保護。
    std::unordered_map<std::uint64_t,std::vector<std::shared_ptr<MetalShader>>> static_sampler_shaders_;
    std::array<Array,4> arrays_;
    State state_;
    GlProgrammable gl_;
    std::optional<std::uint64_t> programmable_execute(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    // 求值器（metal_evaluators.inc）：map 定義不屬於 GL_EVAL_BIT，不隨 PushAttrib 保存。
    struct EvalMap {double u1{0},u2{1},v1{0},v2{1};unsigned uorder{1},vorder{1};std::vector<double> points;};
    std::map<unsigned,EvalMap> eval_maps_;
    const EvalMap& eval_map(unsigned);
    std::array<double,4> eval_value(unsigned,double,double,std::array<double,4>*,std::array<double,4>*);
    void eval_vertex(double,double,bool);
    std::uint64_t evaluator(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    // 選取與回饋模式（metal_select.inc）：命中紀錄與回饋值只在 RenderMode 離開時交給服務層。
    static constexpr std::size_t max_name_stack_depth=128;
    struct SelectState {std::uint32_t size{};bool buffer{},hit{},overflow{};std::vector<std::uint32_t> names,records;std::uint32_t hits{};double min_z{},max_z{};};
    struct FeedbackState {std::uint32_t size{},type{0x0600};bool buffer{},overflow{};std::vector<float> values;};
public:
    struct FeedbackVertex {std::array<double,4> clip{},eye{};Vec color{0,0,0,1},texcoord{0,0,0,1};};
private:
    SelectState select_;FeedbackState feedback_;
    std::array<double,4> window_coordinates(const std::array<double,4>&)const;
    void select_hit(double);void write_hit_record();void feedback_values(std::initializer_list<double>);void feedback_vertex(const FeedbackVertex&);
    void raster_feedback(unsigned token);void feedback_primitive();
    std::uint64_t select_feedback(GlOperation,std::span<const std::uint64_t>,std::span<std::uint8_t>);
    // 使用者剪裁面（metal_clip.inc）：GL_MAX_CLIP_PLANES 為 8，與可程式路徑的 gl_ClipDistance 數量相同。
    static constexpr unsigned max_clip_planes=8;
    std::uint64_t clip_plane(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    std::array<Vec,9> clip_uniform(bool clearing)const;
    // 像素傳輸、glDrawPixels／glCopyPixels 與 glReadPixels 的一般格式（metal_pixel_transfer.inc）。
    struct PixelStore {bool swap{},lsb{};std::size_t row{},skip_rows{},skip_pixels{},align{4};};
    struct PixelGeometry {bool bitmap{};std::size_t element{},group{},stride{};};
    // kind：1 色彩（每像素 RGBA）、2 深度、3 模板。
    struct PixelImage {unsigned width{},height{},kind{};std::vector<float> values;};
    struct PixelDraw {unsigned kind{};id<MTLTexture> image{nil};std::array<float,8> params{};};
    std::array<std::vector<float>,10> pixel_maps_=[]{std::array<std::vector<float>,10> maps;for(auto& map:maps)map.assign(1,0.F);return maps;}();
    PixelDraw pixel_draw_;
    PixelStore pixel_store(bool pack,unsigned width,bool canonical)const;
    static PixelGeometry pixel_geometry(const PixelStore&,unsigned format,unsigned type);
    bool color_transfer_active()const;void color_transfer(std::array<float,4>&)const;
    std::int64_t index_transfer(std::int64_t)const;std::array<float,4> index_to_rgba(std::int64_t)const;std::int64_t stencil_transfer(std::int64_t)const;float depth_transfer(float)const;
    std::uint64_t pixel_transfer(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    std::optional<std::vector<float>> pixel_transfer_query(unsigned pname)const;
    std::optional<PixelImage> unpack_image(unsigned width,unsigned height,unsigned format,unsigned type,std::span<const std::uint8_t>,bool canonical);
    std::pair<std::vector<std::uint64_t>,std::vector<std::uint8_t>> pixels_record(std::span<const std::uint64_t>,std::span<const std::uint8_t>);
    template<class Emit> void window_space(Emit&& emit);
    void draw_pixel_image(const PixelImage&);
    void draw_pixels(std::span<const std::uint64_t>,std::span<const std::uint8_t>);void copy_pixels(std::span<const std::uint64_t>);
    std::vector<float> read_color(std::int32_t x,std::int32_t y,unsigned width,unsigned height);
    std::vector<float> read_depth_stencil(std::int32_t x,std::int32_t y,unsigned width,unsigned height,bool stencil);
    std::uint64_t pack_pixels(std::span<const float>,unsigned channels,unsigned width,unsigned height,unsigned format,unsigned type,bool luminance_sum,std::span<std::uint8_t>);
    void read_pixels(std::span<const std::uint64_t>,std::span<std::uint8_t>);
    void pixel_depth_stencil_state(MTLDepthStencilDescriptor*)const;
    // 累積緩衝與邏輯運算（metal_accumulation.inc）。
    id<MTLTexture> accum_{nil};std::shared_ptr<GpuMemoryReservation> accum_lease_;id<MTLComputePipelineState> accum_pipeline_{nil};
    std::uint64_t accumulation(GlOperation,std::span<const std::uint64_t>);
    std::optional<std::vector<float>> accumulation_query(unsigned pname)const;
    bool logic_active(bool clearing,bool fixed)const;
    void ensure_accum();void accum_compute(unsigned op,float value,Vec clear);void accum_dispatch(unsigned op,float value,Vec clear,MTLScissorRect region);void accum_return(float value);
    // 點畫（metal_stipple.inc）。
    std::uint64_t stipple(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    void line_stipple_counters(std::vector<Vertex>&,bool independent);
    std::array<std::uint32_t,36> stipple_uniform(MTLPrimitiveType,bool clearing)const;
    // glGetTexImage（metal_get_tex_image.inc）。
    std::uint64_t get_tex_image(std::span<const std::uint64_t>,std::span<std::uint8_t>);
    // glTexGen（metal_texgen.inc）。
    std::uint64_t texgen(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    void apply_texgen(const Vec&,Vec&);
    unsigned texgen_mask()const;
    std::shared_ptr<GlBuffer> gl_buffer(unsigned);
    std::shared_ptr<GraphicsResource> gl_buffer_resource(const std::shared_ptr<GlBuffer>&);
    void gl_buffer_update(const std::shared_ptr<GlBuffer>&,std::span<const std::uint8_t>,std::uint32_t);
    std::optional<std::uint64_t> vertex_buffers_execute(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    void gl_link(GlProgram&);
    void gl_stencil(MTLDepthStencilDescriptor*,bool clearing=false,unsigned clear_mask=0);
    void texture_environment(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,std::span<std::uint8_t>);
    void gl_draw(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>);
    void gl_draw_once(GlOperation,std::span<const std::uint64_t>,std::span<const std::uint8_t>,bool&);
    void gl_texture(std::span<const std::uint64_t>,std::span<const std::uint8_t>,bool subimage=false);
    // 固定管線的貼圖目標：GL_TEXTURE_2D 用 state_.binding、GL_TEXTURE_1D 用 state_.binding_1d；其他目標回傳空指標。
    static constexpr unsigned texture_1d_default=0xfffffffeU;
    Texture* bound_texture(unsigned target){if(target==0xde1)return &textures_[state_.binding];if(target==0xde0)return &textures_[state_.binding_1d?state_.binding_1d:texture_1d_default];return nullptr;}
    MTLRenderPassDescriptor* gl_pass(unsigned clear_mask=0);
    unsigned gl_framebuffer_status(bool read=false);
    void gl_read_pixels(std::span<const std::uint64_t>,std::span<std::uint8_t>);
    // framebuffer 物件（metal_gl_program.inc）：擴充清單、renderbuffer 儲存、附件查詢、blit 與樣本數。
    static std::string gl_extensions();
    unsigned gl_max_samples();
    unsigned gl_framebuffer_samples(bool read);
    void gl_renderbuffer_storage(std::span<const std::uint64_t>);
    std::optional<unsigned> gl_attachment_parameter(std::span<const std::uint64_t>);
    void gl_blit(std::span<const std::uint64_t>);
    // 讀回貼圖區域：共享貼圖直接 getBytes，私有貼圖（深度模板、多重取樣解析後）先以 blit 複製到共享緩衝。
    std::vector<std::uint8_t> gl_texture_bytes(id<MTLTexture>,unsigned level,MTLRegion,NSUInteger row_bytes,MTLBlitOption option=MTLBlitOptionNone);
    std::array<std::vector<Matrix>,3> matrices_{{{identity()},{identity()},{identity()}}};
    std::map<unsigned,int> pixel_{{0xcf5,4},{0xd05,4}};
    std::vector<std::map<unsigned,int>> pixel_stack_;
    struct AttributeSnapshot {
        unsigned mask{};State state;unsigned active{};std::array<unsigned,32> units{};
        std::array<unsigned,5> programmable{};std::array<std::array<float,4>,16> current_attributes{};
        std::map<unsigned,std::array<unsigned,6>> texture_parameters;
    };
    std::vector<AttributeSnapshot> attributes_;
    // glPushAttrib／glPopAttrib 與 wglCopyContext 共用：依屬性位元擷取目前狀態，或把快照中的位元群組套回目前狀態。
    AttributeSnapshot capture_attributes(unsigned mask){
        AttributeSnapshot snapshot;snapshot.mask=mask;snapshot.state=state_;
        snapshot.programmable={gl_.src_alpha,gl_.dst_alpha,gl_.equation_rgb,gl_.equation_alpha,gl_.polygon_mode};snapshot.current_attributes=gl_.attribute_values;
        if(mask&0x40000){
            snapshot.active=gl_.active_texture;snapshot.units=gl_.texture_units;snapshot.units[snapshot.active]=state_.binding;
            for(const auto id:snapshot.units)if(const auto t=textures_.find(id);t!=textures_.end())snapshot.texture_parameters[id]={t->second.min,t->second.mag,t->second.s,t->second.t,t->second.anisotropy,t->second.max_level};
        }
        return snapshot;
    }
    void restore_attributes(const AttributeSnapshot& snapshot){
        const auto mask=snapshot.mask;const auto& s=snapshot.state;

        if(mask==0xfffffU)state_=s;
        if(mask&0x10000){state_.grid1=s.grid1;state_.grid2=s.grid2;for(unsigned cap=0xd80;cap<=0xdb8;++cap)if(cap==0xd80 || gl_map_components(cap)){state_.enabled.erase(cap);if(s.enabled.contains(cap))state_.enabled.insert(cap);}}
        if(mask&1)gl_.attribute_values=snapshot.current_attributes;
        if(mask&2)state_.point_size=s.point_size;
        if(mask&0x4000)state_.index_mask=s.index_mask;
        if(mask&0x4000)state_.clear_index=s.clear_index;if(mask&0x20000)state_.list_base=s.list_base;
        if(mask&1){state_.current_index=s.current_index;state_.edge_flag=s.edge_flag;state_.raster_valid=s.raster_valid;state_.raster_position=s.raster_position;state_.raster_color=s.raster_color;state_.raster_texcoord=s.raster_texcoord;state_.raster_index=s.raster_index;state_.raster_distance=s.raster_distance;}
        if(mask&0x40){state_.light_model_ambient=s.light_model_ambient;state_.light_model_local=s.light_model_local;state_.light_model_two_side=s.light_model_two_side;state_.light_model_color_control=s.light_model_color_control;state_.color_material_face=s.color_material_face;state_.color_material_mode=s.color_material_mode;}
        if(mask&0x4000){gl_.src_alpha=snapshot.programmable[0];gl_.dst_alpha=snapshot.programmable[1];gl_.equation_rgb=snapshot.programmable[2];gl_.equation_alpha=snapshot.programmable[3];}
        if(mask&0x20){state_.read_buffer=s.read_buffer;state_.transfer=s.transfer;}
        if(mask&0x200)state_.accum_clear=s.accum_clear;
        if(mask&0x4000){state_.logic_op=s.logic_op;for(const unsigned cap:{0xbf1U,0xbf2U}){state_.enabled.erase(cap);if(s.enabled.contains(cap))state_.enabled.insert(cap);}}
        if(mask&8){state_.polygon_offset=s.polygon_offset;for(const unsigned cap:{0x8037U,0x2a01U,0x2a02U}){state_.enabled.erase(cap);if(s.enabled.contains(cap))state_.enabled.insert(cap);}gl_.polygon_mode=snapshot.programmable[4];state_.cull_face=s.cull_face;state_.front_face=s.front_face;state_.enabled.erase(0xb44);if(s.enabled.contains(0xb44))state_.enabled.insert(0xb44);}

        if(mask&0x40000){
            gl_.active_texture=snapshot.active;gl_.texture_units=snapshot.units;state_.binding=s.binding;state_.binding_1d=s.binding_1d;state_.environments=s.environments;
            for(const unsigned cap:{0xde0U,0xde1U,0xc60U,0xc61U,0xc62U,0xc63U}){state_.enabled.erase(cap);if(s.enabled.contains(cap))state_.enabled.insert(cap);}state_.texgen=s.texgen;
            // 還原參數與綁定，不回退 Push 之後更新的貼圖影像與資源。
            for(const auto& [id,p]:snapshot.texture_parameters){auto& t=textures_[id];t.min=p[0];t.mag=p[1];t.s=p[2];t.t=p[3];t.anisotropy=p[4];t.max_level=p[5];}
        }
        if(mask&1){state_.color=s.color;state_.texcoord=s.texcoord;state_.normal=s.normal;}if(mask&0x40){state_.lights=s.lights;state_.materials=s.materials;for(unsigned cap:{0xb50U,0xb57U,0x4000U,0x4001U,0x4002U,0x4003U,0x4004U,0x4005U,0x4006U,0x4007U}){state_.enabled.erase(cap);if(s.enabled.contains(cap))state_.enabled.insert(cap);}}if(mask&0x8000){state_.fog_hint=s.fog_hint;state_.perspective_hint=s.perspective_hint;}if(mask&0x80){state_.fog=s.fog;state_.enabled.erase(0xb60);if(s.enabled.contains(0xb60))state_.enabled.insert(0xb60);}if(mask&0x100){state_.depth_clear=s.depth_clear;state_.depth_func=s.depth_func;state_.depth_write=s.depth_write;state_.enabled.erase(0xb71);if(s.enabled.contains(0xb71))state_.enabled.insert(0xb71);}if(mask&0x400){state_.stencil=s.stencil;state_.enabled.erase(0xb90);if(s.enabled.contains(0xb90))state_.enabled.insert(0xb90);}if(mask&0x800){state_.viewport=s.viewport;state_.depth_range=s.depth_range;}if(mask&0x1000){state_.matrix_mode=s.matrix_mode;state_.enabled.erase(0xba1);if(s.enabled.contains(0xba1))state_.enabled.insert(0xba1);
            state_.clip_planes=s.clip_planes;for(unsigned cap=0x3000;cap<0x3000+max_clip_planes;++cap){state_.enabled.erase(cap);if(s.enabled.contains(cap))state_.enabled.insert(cap);}}if(mask&0x2000)state_.enabled=s.enabled;if(mask&0x4000){state_.alpha_func=s.alpha_func;state_.alpha_ref=s.alpha_ref;state_.enabled.erase(0xbc0);if(s.enabled.contains(0xbc0))state_.enabled.insert(0xbc0);state_.clear=s.clear;state_.draw_buffer=s.draw_buffer;state_.blend_src=s.blend_src;state_.blend_dst=s.blend_dst;state_.enabled.erase(0xbe2);if(s.enabled.contains(0xbe2))state_.enabled.insert(0xbe2);}if(mask&0x4000)state_.color_mask=s.color_mask;if(mask&4){state_.line_width=s.line_width;state_.line_stipple_factor=s.line_stipple_factor;state_.line_stipple_pattern=s.line_stipple_pattern;state_.enabled.erase(0xb24);if(s.enabled.contains(0xb24))state_.enabled.insert(0xb24);}
        if(mask&0x10)state_.polygon_stipple=s.polygon_stipple;if(mask&8){state_.enabled.erase(0xb42);if(s.enabled.contains(0xb42))state_.enabled.insert(0xb42);}if(mask&0x20)state_.pixel_zoom=s.pixel_zoom;if(mask&0x80000){state_.scissor=s.scissor;state_.enabled.erase(0xc11);if(s.enabled.contains(0xc11))state_.enabled.insert(0xc11);}state_.texgen_mask=texgen_mask();
    }
    GlSharedNames<std::vector<Command>> lists_;
    GlSharedCounter next_list_{1},next_texture_{1};
    unsigned compiling_{},compile_mode_{},recursion_{},error_{},primitive_{};
    bool begun_{},replaying_{};std::vector<Vertex> vertices_;
    std::uint32_t width_{},height_{};int interval_{1};
    // 已取得與已上屏（presentedHandler）的 drawable 數：差值達 maximumDrawableCount-1 時，下一次 nextDrawable 要等垂直同步釋出。
    std::atomic<std::uint64_t> drawables_acquired_{};std::shared_ptr<std::atomic<std::uint64_t>> drawables_presented_=std::make_shared<std::atomic<std::uint64_t>>(0);
    std::uint64_t drawable_limit_{2};
    std::shared_ptr<macos_detail::GuiTiming> timing_=macos_detail::gui_timing();
    std::uint64_t timing_surface_=timing_?timing_->surface():0,timing_frame_{};
    macos_detail::MetalFrameTiming trace_frame(id<MTLCommandBuffer> command,double request){
        if(!timing_)return {};
        macos_detail::MetalFrameTiming record{timing_,timing_surface_,++timing_frame_,width_,height_,request,CACurrentMediaTime()};
        record.submit(command);return record;
    }
    std::uint64_t draws_{},submissions_{},list_bytes_{};unsigned pending_{};
    GlOperation active_operation_{};
    void error(unsigned e){if(std::getenv("X64ARM_GL_TRACE"))std::fprintf(stderr,"[gl-error] operation=%u error=0x%x\n",static_cast<unsigned>(active_operation_),e);if(!error_)error_=e;}
    // 連續繪製沿用的 render encoder 與其附件鍵；任何其他編碼、提交前都先結束。
    id<MTLRenderCommandEncoder> open_render_;std::vector<std::uintptr_t> open_render_key_;std::vector<const GraphicsResource*> open_render_uavs_;std::uint64_t coalesced_draws_{},render_encoders_{};
    // 目前 render encoder 已設定的固定功能狀態（見 graphics_draw）；未設定的項目為空／-1，換 encoder 時整份重設。
    struct RenderShadow {
        id<MTLRenderPipelineState> pipeline;id<MTLDepthStencilState> depth;std::int64_t stencil{-1};std::optional<std::array<float,4>> blend;
        std::optional<std::vector<std::array<float,6>>> viewports;int cull{-1},winding{-1},fill{-1},clip{-1};std::optional<std::array<float,3>> bias;
        std::optional<std::array<NSUInteger,4>> scissor;std::array<std::uint64_t,2> visibility{UINT64_MAX,UINT64_MAX};
    } render_shadow_;
    // 目前 render encoder 各階段（0 頂點、1 片段）各 Metal 索引最後綁定的來源（見 graphics_bind 與頂點緩衝）：來源相同就略過解析 view、
    // 保留資源與重送。記錄的物件已加入本批次 graphics_pending_，encoder 結束前不會釋放，指標相同即同一物件。項目的 generation
    // 不等於 bind_generation_ 即無效，open_render_ 結束或換新時遞增編號；其他途徑寫入同一索引時將項目作廢。只用於沿用中的
    // open_render_，其他 render encoder（不合併的繪製、幾何擷取）照常設定。X64ARM_METAL_BIND_SHADOW=0 關閉。
    struct BindEntry {
        std::uint64_t generation{};const void* source{};const void* buffer{};const void* texture{};const void* backing{};std::uint64_t offset{};
        std::array<std::uint32_t,10> view{};
        bool operator==(const BindEntry&)const=default;
    };
    struct BindShadow {std::array<BindEntry,31> buffers;std::array<BindEntry,128> textures;std::array<BindEntry,16> samplers;};
    std::array<BindShadow,2> bind_shadow_;std::uint64_t bind_generation_{1},binds_skipped_{},binds_set_{};
    BindEntry bind_key(const GraphicsResource*,std::uint64_t,const GraphicsView*,bool)const;
    // 每次繪製分段時間累計（準備、管線、encoder、狀態、綁定、繪製呼叫；見 graphics_draw 的診斷）。
    std::array<std::uint64_t,6> draw_time_ns_{};std::uint64_t draw_time_count_{};
    std::shared_ptr<std::atomic<std::uint64_t>> gpu_busy_ns_=std::make_shared<std::atomic<std::uint64_t>>(0);
    // 診斷：記錄每次結束沿用中 render encoder 的原因（統計字串輸出），找出切斷合併的來源。
    std::map<std::string,std::uint64_t> encoder_breaks_;
    // 診斷：記入 main_gpu_writes_（擋下細分併入側邊緩衝）的工作原因。
    std::map<std::string,std::uint64_t> gpu_write_reasons_;
    // 診斷：graphics_write_buffer 走到上傳路徑的次數，鍵＝(bind<<1)|整塊。
    std::map<std::uint32_t,std::uint64_t> upload_kinds_;
    void end_open_render(const char* why=nullptr){
        if(open_render_){++encoder_breaks_[why?why:"other"];if(auto* trace=metal_pass_trace())std::fprintf(trace,"E why=%s draws=%llu\n",why?why:"other",static_cast<unsigned long long>(coalesced_draws_));metal_chain_update(open_render_);[open_render_ endEncoding];open_render_=nil;open_render_key_.clear();open_render_uavs_.clear();++bind_generation_;}
        if(open_compute_){metal_chain_update(open_compute_);[open_compute_ endEncoding];open_compute_=nil;}
    }
    // 連續 dispatch 共用的 compute encoder（序列 dispatch：每個 dispatch 等前一個完成才開始，等同 D3D12 dispatch 間的 UAV 屏障）；
    // 任何其他編碼或提交經 end_open_render 結束它。X64ARM_METAL_COMPUTE_COALESCE=0 每次 dispatch 各建 encoder。
    id<MTLComputeCommandEncoder> open_compute_;std::uint64_t compute_encoders_{},coalesced_dispatches_{};
    // blit encoder；非同步 GPU 剖析時在起訖取樣（與 compute 同樣 2 個取樣點），讓複製與上傳也計入各標籤的 GPU 時間。
    id<MTLBlitCommandEncoder> blit_encoder(){
        if(const auto base=profile_reserve(true)){
            auto descriptor=[MTLBlitPassDescriptor blitPassDescriptor];auto attachment=descriptor.sampleBufferAttachments[0];
            attachment.sampleBuffer=profile_buffer_;attachment.startOfEncoderSampleIndex=*base;attachment.endOfEncoderSampleIndex=*base+1;
            return [commands_ blitCommandEncoderWithDescriptor:descriptor];
        }
        return [commands_ blitCommandEncoder];
    }
    // 共用運算 encoder 以 Concurrent 派送：dispatch 之間的順序改由 compute_order 依呼叫端語義補 memoryBarrier。
    // D3D11 等依序語義每個 dispatch 前補屏障（等同 Serial）；D3D12 只在應用程式的 barrier 之後補，其間的 dispatch 可在 GPU 上重疊
    // （UE5 Lumen 等大量小型運算 pass 不必逐一排空）。X64ARM_METAL_CONCURRENT_COMPUTE=0 恢復 Serial。
    static bool metal_concurrent_compute() noexcept {static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_CONCURRENT_COMPUTE");return !text || std::string_view(text)!="0";}();return value;}
    bool compute_dirty_{},compute_barrier_pending_{};std::uint64_t compute_barriers_{},compute_overlaps_{};
    id<MTLComputeCommandEncoder> compute_encoder(){
        static const bool coalesce=[] {const auto* text=std::getenv("X64ARM_METAL_COMPUTE_COALESCE");return !text || std::string_view(text)!="0";}();
        if(open_compute_ && coalesce){++coalesced_dispatches_;return open_compute_;}
        begin_commands(true,"dispatch");
        const auto base=profile_reserve(true);
        if(base || metal_concurrent_compute()){
            auto descriptor=[MTLComputePassDescriptor computePassDescriptor];descriptor.dispatchType=metal_concurrent_compute()?MTLDispatchTypeConcurrent:MTLDispatchTypeSerial;
            if(base){auto attachment=descriptor.sampleBufferAttachments[0];attachment.sampleBuffer=profile_buffer_;attachment.startOfEncoderSampleIndex=*base;attachment.endOfEncoderSampleIndex=*base+1;}
            open_compute_=[commands_ computeCommandEncoderWithDescriptor:descriptor];
        }else open_compute_=[commands_ computeCommandEncoder];
        if(!open_compute_)throw std::runtime_error("Metal command encoder 建立失敗");if(auto* trace=metal_pass_trace())std::fprintf(trace,"C\n");
        // 新 encoder 的第一個 dispatch 由 encoder 之間的資源追蹤／fence 排序，不需屏障。
        compute_dirty_=false;compute_barrier_pending_=false;
        metal_chain_wait(open_compute_);++compute_encoders_;return open_compute_;
    }
    // 在同一個 Concurrent encoder 內排序：前面已有 dispatch 時，下列任一成立就補記憶體屏障——呼叫端要求依序（stage 為空或
    // !explicit_uav_order）、之後收到過應用程式的 barrier，或本次以 SRV、CBV、已解析的 SRV／CBV 描述元表項目或間接參數
    // 讀取自上次屏障以來任何 dispatch 以 UAV 寫入的資源（D3D12 這時本應有轉換 barrier，保守處理漏下的程式）。
    // UAV 對 UAV 不補：D3D12 規範明定應用程式確定存取順序無關時可不下 UAV barrier，UE5 RDG 的 UAV overlap 即以此讓
    // 連續 dispatch 重疊（SILENT HILL f 改 Concurrent 約 +17%，對 UAV 也補屏障則回到 Serial 的幀率）。無界描述元表不追蹤。
    std::vector<const GraphicsResource*> compute_written_;
    void compute_order(id<MTLComputeCommandEncoder> encoder,const GraphicsStage* stage,const GraphicsResource* extra=nullptr){
        if(!metal_concurrent_compute()){compute_dirty_=true;return;}
        if(compute_dirty_){
            bool barrier=!stage || !stage->explicit_uav_order || compute_barrier_pending_ || compute_written_.size()>64;
            if(!barrier){
                const auto written=[&](const GraphicsResource* r){return r && std::find(compute_written_.begin(),compute_written_.end(),r)!=compute_written_.end();};
                barrier=written(extra);
                for(const auto& v:stage->resources)if(!barrier && written(v.resource.get()))barrier=true;
                for(const auto& c:stage->constants)if(!barrier && written(c.get()))barrier=true;
                for(const auto& t:stage->tables)if(t.type==6 || t.type==8 || t.type==10)for(const auto& v:t.views)if(!barrier && written(v.resource.get()))barrier=true;
            }
            if(barrier){[encoder memoryBarrierWithScope:MTLBarrierScopeBuffers|MTLBarrierScopeTextures];++compute_barriers_;compute_written_.clear();}
            else ++compute_overlaps_;
        }else compute_written_.clear();
        compute_barrier_pending_=false;compute_dirty_=true;
        if(stage){
            for(const auto& v:stage->unordered)if(v.resource)compute_written_.push_back(v.resource.get());
            for(const auto& t:stage->tables)if(t.type==7 || t.type==9)for(const auto& v:t.views)if(v.resource)compute_written_.push_back(v.resource.get());
        }
    }
    void ensure_commands(bool gpu_work){if(!commands_){
            // 診斷：X64ARM_METAL_LABELS 時保留每個 encoder 的執行狀態，GPU 錯誤訊息可指出是哪個 encoder（標籤含著色器內容雜湊）。
            static const bool encoder_status=std::getenv("X64ARM_METAL_LABELS")!=nullptr;
            if(encoder_status){auto descriptor=[MTLCommandBufferDescriptor new];descriptor.errorOptions=MTLCommandBufferErrorOptionEncoderExecutionStatus;commands_=[queue_ commandBufferWithDescriptor:descriptor];}
            else commands_=[queue_ commandBuffer];
            commands_gpu_work_=false;if(metal_timeline())commands_begin_=CACurrentMediaTime();
            // 分塊對映更新在另一個（Metal 4）佇列完成：之後建立的命令緩衝先等它的事件值。
            if(commands_ && sparse_wait_>sparse_waited_){[commands_ encodeWaitForEvent:sparse_event_ value:sparse_wait_];sparse_waited_=sparse_wait_;}}
        if(!commands_)throw std::runtime_error("Metal command buffer 建立失敗");commands_gpu_work_|=gpu_work;}
    // D3D12 描述元表使用後建立的 encoder 串接 fence（見 metal_command_encoder.hpp）；nil 表示未啟用。
    id<MTLFence> encoder_chain_fence_;
    // 批次提交對齊 render pass（X64ARM_METAL_BATCH_PASS=0 關閉）：累計命令數到上限時若 render encoder 還開著，不在 pass 中間提交，
    // 改在 pass 自然結束（begin_commands）時補提交。否則一個大 pass 每 128 個命令就被切開，每段都要重新載入／寫回整張附件。
    // 33 號遠征隊 720p：每幀 render encoder 141 → 121、提交 23.6 → 9.4，GPU 忙碌約少 9%，CPU 等 GPU 約少 2 ms。
    // X64ARM_METAL_BATCH=1024 的大批次不同：雙人成行提交太晚，CPU 每幀多等 GPU 5 ms（36 對 45 fps）。
    static bool batch_pass_aligned(){static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_BATCH_PASS");return !text || std::string_view(text)!="0";}();return value;}
    bool flushing_{};
    // 單一 pass 命令太多時仍要提交，否則 GPU 要等到 pass 結束才開工（FF8 大部分繪製都在同一個 pass，完全對齊時平均約少 3%）。
    // X64ARM_METAL_BATCH_PASS_LIMIT=<命令數>。
    static std::uint32_t batch_pass_limit(){static const std::uint32_t value=[] {const auto* text=std::getenv("X64ARM_METAL_BATCH_PASS_LIMIT");return text?static_cast<std::uint32_t>(std::strtoul(text,nullptr,10)):1024U;}();return value;}
    void batch_commit(){if(pending_>=metal_batch_limit() && (!open_render_ || !batch_pass_aligned() || pending_>=batch_pass_limit()))flush(false,"batch_128");}
    // 側邊命令緩衝：細分因子的 compute 編在這裡，並在主命令緩衝之前提交，開啟中的 render encoder 不必為它結束
    //（TBDR 上每結束一次 pass 就要存回再載入附件；《古墓奇兵：崛起》地熱谷每幀約 40 次）。只有主命令緩衝到目前為止
    // 沒有編入繪製以外的 GPU 寫入（main_gpu_writes_==0）時才可用：側邊緩衝整個排在主緩衝之前執行，不能讀主緩衝的輸出。
    // main_gpu_writes_：目標不明的 GPU 工作（一律擋下側邊緩衝）；main_uav_writes_：運算、UAV 繪製、串流輸出、UAV 清除（擋下讀取 UAV／串流輸出綁定緩衝的細分）。
    // 上傳與緩衝複製改在資源上蓋 gpu_write_mark，只擋讀到該資源的細分。tess_main_ 依序記錄退回主緩衝的原因：沒有開啟中的 pass、目標不明的寫入、
    // 讀到本緩衝寫過的資源、VS／HS 讀貼圖或緩衝 SRV、其他（D3D12 串接、剖析或傾印）。
    id<MTLCommandBuffer> side_commands_=nil;std::uint64_t main_gpu_writes_=0,main_uav_writes_=0,main_texture_writes_=0,side_computes_=0;std::array<std::uint64_t,5> tess_main_{};
    void note_gpu_buffer_write(MetalResource& resource){resource.gpu_write_mark=submissions_+1;}
    // 繪製目標、深度、清除與貼圖複製的目的也蓋同一個標記；mipmap、resolve 等較少見的貼圖寫入記入 main_texture_writes_（擋下讀貼圖的細分）。
    void note_gpu_write(const std::shared_ptr<GraphicsResource>& resource){if(resource)note_gpu_buffer_write(metal_resource(resource));}
    bool written_in_main(const std::shared_ptr<GraphicsResource>& resource){
        if(!resource)return false;auto& r=metal_resource(resource);
        return r.gpu_write_mark==submissions_+1 || (main_uav_writes_ && (r.desc.bind&0x90U));}
    static bool tessellation_coalesce() noexcept {static const bool value=[] {const auto* text=std::getenv("X64ARM_METAL_TESSELLATION_COALESCE");return !text || std::string_view(text)!="0";}();return value;}
    void begin_commands(bool gpu_work=true,const char* why=nullptr){
        // 細分 compute 排到主命令緩衝之前的前提是它讀的緩衝沒有在主緩衝內被 GPU 寫過：
        // 只寫附件、貼圖或自用暫存緩衝的工作不必記；上傳與緩衝複製在資源上蓋標記；運算／UAV／串流輸出記入 main_uav_writes_；其餘（未標原因）一律視為目標不明。
        static constexpr const char* texture_only[]{"clear","tessellation","timestamp","present","resolve","mips","temporal-upscale","copy_bc_cast","copy_depth_cast",
            "copy_buffer_texture","copy_texture_buffer","copy","upload","blit"};
        static constexpr const char* uav_writes[]{"dispatch","clear_unordered_buffer","clear_unordered_texture","stream_output","geometry"};
        static constexpr const char* texture_writes[]{"mips","resolve","temporal-upscale","copy_bc_cast","copy_depth_cast"};
        const auto listed=[&](const auto& names){return why && std::any_of(std::begin(names),std::end(names),[&](const char* name){return !std::strcmp(why,name);});};
        if(why && !std::strncmp(why,"draw_",5)){}
        else if(listed(uav_writes))++main_uav_writes_;
        else if(listed(texture_writes))++main_texture_writes_;
        // 只開命令緩衝、不編入 GPU 工作的呼叫（跨裝置交接的事件訊號與等待）不算寫入：原本每幀兩次記成目標不明，
        // 之後整個命令緩衝的細分都不能排到側邊緩衝（Fire Strike 每幀約 19 次因此結束 render pass）。交接來的資源另蓋寫入標記。
        else if(gpu_work && !listed(texture_only)){++main_gpu_writes_;++gpu_write_reasons_[why?why:"none"];}
        const bool had_render=open_render_!=nil;end_open_render(why);
        // GPU 剖析：每個 encoder 各用一個命令緩衝並等它完成，命令緩衝不重疊，時間才能歸屬到 encoder 標籤（FPS 不可比較）。
        if(metal_gpu_profile() && !metal_gpu_profile_async() && commands_ && !flushing_ && !hang_labels_.empty())flush(true,"gpu_profile");
        else if(had_render && !flushing_ && batch_pass_aligned() && pending_>=metal_batch_limit())flush(false,"batch_pass");
        materialize_clears();ensure_commands(gpu_work);metal_encoder_chain=encoder_chain_fence_;}
    // 延後的 render target 清除（見 graphics_clear）：下一個 render pass 附加同一目標且尺寸相同時改用該附件的 load action，
    // 其他任何編碼、提交或 CPU 等待之前都先補編碼成獨立清除 pass。目標以 MetalRenderTarget 的 view 物件比對。
    struct PendingClear {std::shared_ptr<GraphicsResource> resource;id<MTLTexture> texture;unsigned plane{},width{},height{};bool volume{};std::array<float,4> values{};std::uint32_t flags{};};
    std::vector<PendingClear> pending_clears_;std::uint64_t clears_folded_{},clears_encoded_{};
    void encode_clear(id<MTLTexture> texture,unsigned slice,bool volume,const std::array<float,4>& values,std::uint32_t flags);
    void materialize_clears(){
        if(pending_clears_.empty())return;
        auto list=std::move(pending_clears_);pending_clears_.clear();
        for(const auto& clear:list){encode_clear(clear.texture,clear.plane,clear.volume,clear.values,clear.flags);graphics_pending_.push_back(clear.resource);++clears_encoded_;}
    }
    void retire_front(bool wait){
        auto command=flights_.front().command;
        if(wait && command.status<MTLCommandBufferStatusCompleted){
            const auto begin=std::chrono::steady_clock::now();
            // 診斷：X64ARM_METAL_LABELS 時定期回報等不到完成的命令緩衝（Committed＝排隊中、Scheduled＝GPU 執行中）與在途清單。
            static const bool watch_hang=std::getenv("X64ARM_METAL_LABELS")!=nullptr;
            if(watch_hang){
                auto next_report=begin+std::chrono::seconds(15);
                while(command.status<MTLCommandBufferStatusCompleted){
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    if(std::chrono::steady_clock::now()<next_report)continue;
                    if(next_report==begin+std::chrono::seconds(15) && !flights_.front().labels.empty()){
                        // 只列第一次：卡住的著色器就在最前面批次的這份清單裡。
                        std::string names;for(const auto& flight:flights_){names+=" || "+std::string(flight.command.label?flight.command.label.UTF8String:"?")+":"+std::to_string(static_cast<int>(flight.command.status));for(const auto& label:flight.labels)names+=" | "+hang_describe(label);}
                        std::fprintf(stderr,"[metal-hang-labels] count=%zu%s\n",flights_.front().labels.size(),names.c_str());
                    }
                    next_report+=std::chrono::seconds(30);
                    std::string report;for(const auto& flight:flights_)report+=" "+std::to_string(static_cast<int>(flight.command.status))+":"+(flight.command.label?flight.command.label.UTF8String:"?");
                    std::fprintf(stderr,"[metal-hang] waited=%llds flights=%zu%s open=%s\n",static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now()-begin).count()),flights_.size(),report.c_str(),commands_?"yes":"no");std::fflush(stderr);
                }
            }
            [command waitUntilCompleted];++wait_count_;
            wait_ns_+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());
        }
        if(command.status==MTLCommandBufferStatusError && metal_innocent_victim(command)){flights_.pop_front();return;}
        if(command.status==MTLCommandBufferStatusError){
            std::string detail;
            // 真正出錯的 encoder 不一定在最前面的命令緩衝；掃過所有在途批次，故障者排在最前面。
            std::string faulted;
            for(const auto& flight:flights_){
                [flight.command waitUntilCompleted];
                if(flight.command.status!=MTLCommandBufferStatusError)continue;
                detail+=" {"+std::string(flight.command.label?flight.command.label.UTF8String:"?")+" code="+std::to_string(static_cast<long>(flight.command.error.code))+"}";
                if(!flight.labels.empty()){
                    std::string names;for(const auto& label:flight.labels)names+=" | "+hang_describe(label);
                    std::fprintf(stderr,"[metal-fault-labels] %s count=%zu%s\n",flight.command.label?flight.command.label.UTF8String:"?",flight.labels.size(),names.c_str());
                }
                if(NSArray* encoders=flight.command.error.userInfo[MTLCommandBufferEncoderInfoErrorKey])for(id<MTLCommandBufferEncoderInfo> info in encoders){
                    if(info.errorState==MTLCommandEncoderErrorStateFaulted)faulted+=" [faulted "+std::string(info.label?info.label.UTF8String:"?")+"]";
                    else if(info.errorState==MTLCommandEncoderErrorStatePending)faulted+=" [pending "+std::string(info.label?info.label.UTF8String:"?")+"]";
                }
            }
            throw std::runtime_error("Metal GPU command failed："+std::string(command.error.localizedDescription.UTF8String)+faulted+detail);
        }
        flights_.pop_front();
    }
    void reap(){while(!flights_.empty() && flights_.front().command.status>=MTLCommandBufferStatusCompleted)retire_front(false);}
    void flush(bool wait,const char* why="flush"){
        struct Flushing {bool& flag;bool previous;~Flushing(){flag=previous;}} flushing_scope{flushing_,std::exchange(flushing_,true)};
        end_open_render(why);materialize_clears();end_open_render(why);
        reap();
        if(commands_){
            if(flights_.size()>=flight_limit_)retire_front(true);
            // 在 commit 之前配置追蹤節點；資源／額度保留至 GPU 完成，避免非同步重用。
            flights_.emplace_back();auto& flight=flights_.back();flight.command=commands_;flight.labels=std::move(hang_labels_);hang_labels_.clear();
            flight.leases=std::move(pending_leases_);flight.objects=std::move(graphics_pending_);flight.textures=std::move(retired_textures_);retired_textures_.clear();
            // 完成旗標供 D3D11 事件查詢輪詢；回呼只寫旗標，不觸碰後端狀態。
            flight.done=commands_done_?std::move(commands_done_):std::make_shared<std::atomic<bool>>(false);commands_done_=nullptr;auto done=flight.done;
            flight.relays=commands_relays_?std::move(commands_relays_):std::make_shared<MetalFenceRelays>();commands_relays_=nullptr;auto relays=flight.relays;
            // GPU 忙碌時間累計供診斷（CPU／GPU 瓶頸判斷）；只讀命令緩衝時間戳，不觸碰後端狀態。
            auto gpu_ns=gpu_busy_ns_;
            const bool profile_async=metal_gpu_profile_async();
            const std::string profile_key=metal_gpu_profile() && !profile_async?metal_gpu_profile_key(flight.labels):std::string{};
            std::uint64_t profile_vertices=0;for(const auto& label:flight.labels)profile_vertices+=label.vertices;
            id<MTLCounterSampleBuffer> profile_samples=hang_samples_;hang_samples_=nil;
            // 非同步剖析：標籤在 CPU 端先切成各 encoder 的鍵，回呼只解析時間戳。
            struct SegmentKey {std::string key;unsigned base{};bool compute{};std::uint64_t vertices{};};
            auto segment_keys=std::make_shared<std::vector<SegmentKey>>();
            auto label_names=std::make_shared<std::vector<std::pair<int,std::string>>>(); // 長命令緩衝診斷：全部標籤與所屬取樣段（-1＝第一段之前）。
            id<MTLCounterSampleBuffer> segment_samples=nil;unsigned segment_used=0;id<MTLDevice> profile_device=device_;
            if(profile_async && profile_buffer_ && !profile_segments_.empty()){
                for(std::size_t i=0;i<profile_segments_.size();++i){
                    const auto& segment=profile_segments_[i];
                    const auto first=std::min(segment.label,flight.labels.size());
                    const auto last=i+1<profile_segments_.size()?std::min(profile_segments_[i+1].label,flight.labels.size()):flight.labels.size();
                    const std::vector<HangLabel> part(flight.labels.begin()+static_cast<std::ptrdiff_t>(first),flight.labels.begin()+static_cast<std::ptrdiff_t>(last));
                    std::uint64_t vertices=0;for(const auto& label:part)vertices+=label.vertices;
                    segment_keys->push_back({metal_gpu_profile_key(part),segment.base,segment.compute,vertices});
                }
                segment_samples=profile_buffer_;segment_used=profile_used_;
                for(std::size_t i=0,segment=0;i<flight.labels.size();++i){
                    while(segment<profile_segments_.size() && profile_segments_[segment].label<=i)++segment;
                    label_names->push_back({static_cast<int>(segment)-1,flight.labels[i].name});
                }
            }
            profile_buffer_=nil;profile_used_=0;profile_segments_.clear();
            // 時間線診斷（X64ARM_METAL_TIMELINE=<檔案>）：每個命令緩衝的開始編碼、提交、GPU 起訖（同為宿主秒）與提交原因、累計 encoder／繪製數，
            // 用來找 GPU 閒置時在等哪一段 CPU 編碼。
            std::FILE* const timeline=metal_timeline();const double timeline_begin=commands_begin_,timeline_commit=timeline?CACurrentMediaTime():0;
            const char* const timeline_why=why;const auto timeline_encoders=render_encoders_+compute_encoders_;const auto timeline_draws=draws_;const auto timeline_seq=submissions_;
            [commands_ addCompletedHandler:^(id<MTLCommandBuffer> buffer){
                const auto start=buffer.GPUStartTime,end=buffer.GPUEndTime;
                if(timeline){static std::mutex timeline_mutex;const std::lock_guard lock(timeline_mutex);
                    std::fprintf(timeline,"%llu %.6f %.6f %.6f %.6f %llu %llu %s\n",static_cast<unsigned long long>(timeline_seq),timeline_begin,timeline_commit,start,end,
                        static_cast<unsigned long long>(timeline_encoders),static_cast<unsigned long long>(timeline_draws),timeline_why?timeline_why:"-");}
                if(segment_samples && segment_used && end>start){
                    // 時間戳單位依裝置而定：以 sampleTimestamps 與 CACurrentMediaTime 兩次取樣換算成秒（首次只建立基準）。
                    static std::mutex calibration_mutex;static double base_media=0,seconds_per_tick=0;static MTLTimestamp base_gpu=0;
                    double scale=0;
                    {const std::lock_guard lock(calibration_mutex);
                        MTLTimestamp cpu=0,gpu=0;const double media=CACurrentMediaTime();
                        if(!base_gpu || (media-base_media>2 && seconds_per_tick<=0)){
                            [profile_device sampleTimestamps:&cpu gpuTimestamp:&gpu];
                            if(!base_gpu){base_gpu=gpu;base_media=media;}else if(gpu>base_gpu)seconds_per_tick=(media-base_media)/static_cast<double>(gpu-base_gpu);
                        }
                        scale=seconds_per_tick;}
                    NSData* resolved=[segment_samples resolveCounterRange:NSMakeRange(0,segment_used)];
                    if(scale>0 && resolved && resolved.length>=segment_used*sizeof(MTLCounterResultTimestamp)){
                        const auto* stamps=static_cast<const MTLCounterResultTimestamp*>(resolved.bytes);
                        const auto valid=[&](unsigned i){return stamps[i].timestamp!=MTLCounterErrorValue && stamps[i].timestamp!=0;};
                        double sampled=0;
                        // 診斷：GPU 時間超過 X64ARM_METAL_GPU_PROFILE_LONG_MS（預設 10）的命令緩衝，逐 encoder 記錄相對起訖（前 40 個），找出緩衝內的空檔與重負載 encoder。
                        static const double long_seconds=[] {const auto* text=std::getenv("X64ARM_METAL_GPU_PROFILE_LONG_MS");return (text?std::strtod(text,nullptr):10.0)/1000.0;}();
                        static std::atomic<unsigned> long_dumps{0};
                        std::FILE* long_file=nullptr;std::uint64_t long_origin=0;
                        // X64ARM_METAL_GPU_PROFILE_LONG_TRIGGER=<檔案>：該檔案出現後才開始記錄（避開讀取階段的大量上傳）。
                        static const char* const long_trigger=std::getenv("X64ARM_METAL_GPU_PROFILE_LONG_TRIGGER");
                        if(end-start>=long_seconds && (!long_trigger || access(long_trigger,F_OK)==0) && long_dumps.fetch_add(1)<40){
                            long_file=std::fopen((std::string(metal_gpu_profile_path())+".long").c_str(),"a");
                            for(const auto& segment:*segment_keys)for(unsigned i=0;i<(segment.compute?2U:4U);++i)if(valid(segment.base+i) && (!long_origin || stamps[segment.base+i].timestamp<long_origin))long_origin=stamps[segment.base+i].timestamp;
                            std::uint64_t long_last=0;for(const auto& segment:*segment_keys)for(unsigned i=0;i<(segment.compute?2U:4U);++i)if(valid(segment.base+i))long_last=std::max<std::uint64_t>(long_last,stamps[segment.base+i].timestamp);
                            // 以完成時的新取樣換算宿主時間：第一個 encoder 開始前、最後一個 encoder 結束後各有多少命令緩衝時間。
                            MTLTimestamp cpu_now=0,gpu_now=0;[profile_device sampleTimestamps:&cpu_now gpuTimestamp:&gpu_now];const double host_now=CACurrentMediaTime();
                            const auto host=[&](std::uint64_t tick){return host_now-static_cast<double>(static_cast<std::int64_t>(gpu_now-tick))*scale;};
                            if(long_file)std::fprintf(long_file,"=== cb %.3f ms segments %zu head %.3f ms tail %.3f ms\n",1000*(end-start),segment_keys->size(),1000*(host(long_origin)-start),1000*(end-host(long_last)));
                        }
                        for(const auto& segment:*segment_keys){
                            const auto b=segment.base;std::uint64_t first=~std::uint64_t{0},last=0,vertex_ticks=0,fragment_ticks=0;
                            const unsigned count=segment.compute?2U:4U;
                            for(unsigned i=0;i<count;++i)if(valid(b+i)){first=std::min<std::uint64_t>(first,stamps[b+i].timestamp);last=std::max<std::uint64_t>(last,stamps[b+i].timestamp);}
                            if(!segment.compute){
                                if(valid(b) && valid(b+1) && stamps[b+1].timestamp>stamps[b].timestamp)vertex_ticks=stamps[b+1].timestamp-stamps[b].timestamp;
                                if(valid(b+2) && valid(b+3) && stamps[b+3].timestamp>stamps[b+2].timestamp)fragment_ticks=stamps[b+3].timestamp-stamps[b+2].timestamp;
                            }
                            const double seconds=last>first?static_cast<double>(last-first)*scale:0;sampled+=seconds;
                            if(long_file && last>=first && first>=long_origin)std::fprintf(long_file,"%9.3f %9.3f %8.3f %s\n",1000*static_cast<double>(first-long_origin)*scale,1000*static_cast<double>(last-long_origin)*scale,1000*seconds,segment.key.c_str());
                            metal_gpu_profile_add(segment.key.empty()?std::string("?"):segment.key,seconds,segment.vertices,vertex_ticks,fragment_ticks);
                        }
                        if(long_file){for(const auto& [segment,name]:*label_names)std::fprintf(long_file,"  L %3d %s\n",segment,name.c_str());std::fclose(long_file);}
                        metal_gpu_profile_add("= command-buffer",end-start,0,0,0);
                        metal_gpu_profile_add("= unsampled",std::max(0.0,(end-start)-sampled),0,0,0);
                    }
                }
                if(!profile_key.empty() && end>start){
                    std::uint64_t vertex_ticks=0,fragment_ticks=0;
                    if(profile_samples){NSData* resolved=[profile_samples resolveCounterRange:NSMakeRange(0,4)];
                        if(resolved && resolved.length>=4*sizeof(MTLCounterResultTimestamp)){const auto* stamps=static_cast<const MTLCounterResultTimestamp*>(resolved.bytes);
                            if(stamps[0].timestamp!=MTLCounterErrorValue && stamps[1].timestamp>stamps[0].timestamp)vertex_ticks=stamps[1].timestamp-stamps[0].timestamp;
                            if(stamps[2].timestamp!=MTLCounterErrorValue && stamps[3].timestamp>stamps[2].timestamp)fragment_ticks=stamps[3].timestamp-stamps[2].timestamp;}}
                    metal_gpu_profile_add(profile_key,end-start,profile_vertices,vertex_ticks,fragment_ticks);
                }
                if(end>start){gpu_ns->fetch_add(static_cast<std::uint64_t>((end-start)*1e9),std::memory_order_relaxed);metal_stall_note("gpu_command_buffer",static_cast<std::uint64_t>((end-start)*1e6));}
                done->store(true,std::memory_order_release);relays->fire();}];
            static const bool label_commands=std::getenv("X64ARM_METAL_LABELS")!=nullptr;
            if(label_commands)commands_.label=[NSString stringWithFormat:@"%s#%llu",why,static_cast<unsigned long long>(submissions_)];
            // GPU 卡住防護監看每個命令緩衝；診斷模式（X64ARM_METAL_LABELS）卡住時附上該批次的繪圖標籤。
            std::function<std::string()> describe_hang;
            if(!flight.labels.empty())describe_hang=[labels=std::make_shared<const std::vector<HangLabel>>(flight.labels)]{std::string text;for(const auto& label:*labels)text+=" | "+hang_describe(label);return text;};
            if(side_commands_){watch_gpu_commands(side_commands_);[side_commands_ commit];side_commands_=nil;}main_gpu_writes_=0;main_uav_writes_=0;main_texture_writes_=0;
            // 分塊對映更新要排在這批工作之後：命令緩衝結尾送出事件值，Metal 4 佇列等到它才更新對映。
            if(sparse_signal_){[commands_ encodeSignalEvent:sparse_event_ value:sparse_signal_];sparse_signal_=0;}
            if(commands_gpu_work_)track_gpu_commands(commands_,describe_hang);else watch_gpu_commands(commands_,describe_hang);[commands_ commit];commands_=nil;pending_leases_.clear();graphics_pending_.clear();pending_=0;++submissions_;
            flight_peak_=std::max(flight_peak_,flights_.size());
        }
        // 沒有開啟中的命令時，退役紋理隨最後一個在途批次釋放（同一佇列依序完成）；沒有在途批次即可直接釋放。
        if(!retired_textures_.empty()){
            if(flights_.empty())retired_textures_.clear();
            else{auto& last=flights_.back().textures;for(auto& texture:retired_textures_)last.push_back(std::move(texture));retired_textures_.clear();}
        }
        if(wait){
            while(!flights_.empty())retire_front(true);
            // 明確同步已完成全部 GPU 使用；釋放暫存額度，非同步批次仍共用上傳 chunk。
            upload_chunk_.reset();upload_chunk_used_=0;
        }
    }
    void wait_resource(const std::shared_ptr<GraphicsResource>& resource){
        materialize_clears();
        const auto uses=[&](const auto& objects){return metal_batch_uses(objects,resource);};
        if(uses(graphics_pending_))flush(false,"wait_resource");else reap();
        std::size_t through=0;for(std::size_t n=0;n<flights_.size();++n)if(uses(flights_[n].objects))through=n+1;
        if(through)++resource_wait_count_;
        // 同一 queue 保證先後；只等待最後使用此資源的批次，保留後續無關工作。
        while(through--)retire_front(true);
    }
    bool graphics_upload_buffer(const std::shared_ptr<GraphicsResource>&,std::span<const std::uint8_t>,std::uint32_t);
    // 上傳暫存塊：小型緩衝上傳依序切分同一個共享緩衝當 blit 來源（原本每次上傳都新建 staging 緩衝，含核心配置與清零）。
    // 暫存塊隨使用它的命令列入 graphics_pending_，保留到 GPU 完成；用完就換新的，不回收重用。
    std::shared_ptr<GraphicsResource> upload_chunk_;std::uint32_t upload_chunk_used_{};
    bool graphics_replace_buffer(const std::shared_ptr<GraphicsResource>&,std::span<const std::uint8_t>);
    bool graphics_replace_texture(const std::shared_ptr<GraphicsResource>&);
    void write_texture_unwaited(const GraphicsView&,std::span<const std::uint8_t>,std::uint32_t,std::uint32_t);
    std::uint64_t texture_discard_renames_{};
    void graphics_write_buffer(const std::shared_ptr<GraphicsResource>&,std::span<const std::uint8_t>,std::uint32_t);
    // Windows 的 flip model 交換鏈接管視窗後，GDI 內容不再顯示。GDI raster 以子 view 疊在同一個 NSView 上，
    // 會蓋住本 context 替換的 view 圖層：呈現時隱藏，卸離時恢復。
    void raster_overlays(bool hidden){
        if(!view_)return;bool changed=false;
        for(NSView* sub in view_.subviews)if([sub.identifier isEqualToString:@"x64arm-raster-presentation"] && sub.hidden!=hidden){sub.hidden=hidden;changed=true;}
        if(changed)[CATransaction flush];
    }
    void detach(){if(!view_)return;auto it=metal_view_users.find((__bridge void*)view_);if(it!=metal_view_users.end()){
        raster_overlays(false);
        if(view_.layer==layer_)view_.layer=it->second.original;
        if(--it->second.count==0){view_.layer=it->second.original;view_.wantsLayer=it->second.wanted;if([view_ respondsToSelector:NSSelectorFromString(@"setOpenGLManaged:")])[view_ setValue:@NO forKey:@"openGLManaged"];metal_view_users.erase(it);[view_ setNeedsDisplay:YES];}}
        view_=nil;layer_=nil;
    }
    Matrix& matrix(){return matrices_[state_.matrix_mode-0x1700].back();}
    static MTLSamplerAddressMode address_mode(unsigned value){
        switch(value){case 0x2901:return MTLSamplerAddressModeRepeat;case 0x8370:return MTLSamplerAddressModeMirrorRepeat;case 0x812d:return MTLSamplerAddressModeClampToBorderColor;default:return MTLSamplerAddressModeClampToEdge;}
    }
    // GL 1.1 因子加上 EXT_blend_color 的 CONSTANT_COLOR／ONE_MINUS_CONSTANT_COLOR／CONSTANT_ALPHA／ONE_MINUS_CONSTANT_ALPHA。
    static bool factor(unsigned x){return x<=1 || (x>=0x300 && x<=0x308) || (x>=0x8001 && x<=0x8004);}
    static MTLBlendFactor blend(unsigned x){switch(x){case 0:return MTLBlendFactorZero;case 1:return MTLBlendFactorOne;case 0x300:return MTLBlendFactorSourceColor;case 0x301:return MTLBlendFactorOneMinusSourceColor;case 0x302:return MTLBlendFactorSourceAlpha;case 0x303:return MTLBlendFactorOneMinusSourceAlpha;case 0x304:return MTLBlendFactorDestinationAlpha;case 0x305:return MTLBlendFactorOneMinusDestinationAlpha;case 0x306:return MTLBlendFactorDestinationColor;case 0x307:return MTLBlendFactorOneMinusDestinationColor;case 0x8001:return MTLBlendFactorBlendColor;case 0x8002:return MTLBlendFactorOneMinusBlendColor;case 0x8003:return MTLBlendFactorBlendAlpha;case 0x8004:return MTLBlendFactorOneMinusBlendAlpha;default:return MTLBlendFactorSourceAlphaSaturated;}}
    id<MTLRenderPipelineState> pipeline(bool clear,bool color_write=true,bool fixed=false,MTLPixelFormat color_format=MTLPixelFormatBGRA8Unorm,MTLPixelFormat depth_format=MTLPixelFormatDepth32Float_Stencil8,unsigned samples=1){
        // 邏輯運算與 GL_RETURN 取代混色。
        const bool logic=logic_active(clear,fixed);const bool blending=!clear && !logic && pixel_draw_.kind!=4 && state_.enabled.contains(0xbe2);const std::uint64_t flags=(logic?1ULL<<49:0)|(blending?1ULL:0ULL)|(std::uint64_t{state_.blend_src}<<1)|(std::uint64_t{state_.blend_dst}<<16)|(color_write?1ULL<<40:0)|(fixed?1ULL<<41:0)|(std::uint64_t{state_.color_mask&15U}<<42)|(std::uint64_t{pixel_draw_.kind}<<46);
        MetalPipelineKey fields;fields<<'f'<<flags<<color_format<<depth_format<<samples<<gl_.src_alpha<<gl_.dst_alpha<<gl_.equation_rgb<<gl_.equation_alpha;const auto& key=fields.str();
        if(const auto found=gl_pipelines_.get(key))return *found;
        auto desc=[MTLRenderPipelineDescriptor new];desc.vertexFunction=[library_ newFunctionWithName:fixed?@"fixed_vertex_main":@"vertex_main"];desc.fragmentFunction=[library_ newFunctionWithName:pixel_draw_.kind==1?(logic?@"fragment_pixels_logic":@"fragment_pixels"):pixel_draw_.kind==2?(logic?@"fragment_pixels_depth_logic":@"fragment_pixels_depth"):pixel_draw_.kind==3?@"fragment_pixels_stencil":pixel_draw_.kind==4?@"fragment_accum_return":logic?@"fragment_main_logic":@"fragment_main"];desc.colorAttachments[0].pixelFormat=color_format;desc.depthAttachmentPixelFormat=depth_format;desc.stencilAttachmentPixelFormat=depth_format==MTLPixelFormatDepth32Float_Stencil8?depth_format:MTLPixelFormatInvalid;desc.sampleCount=samples;
        auto attachment=desc.colorAttachments[0];attachment.blendingEnabled=blending;attachment.sourceRGBBlendFactor=blend(state_.blend_src);attachment.sourceAlphaBlendFactor=blend(gl_.src_alpha);attachment.destinationRGBBlendFactor=blend(state_.blend_dst);attachment.destinationAlphaBlendFactor=blend(gl_.dst_alpha);const auto equation=[](unsigned v){switch(v){case 0x800a:return MTLBlendOperationSubtract;case 0x800b:return MTLBlendOperationReverseSubtract;case 0x8007:return MTLBlendOperationMin;case 0x8008:return MTLBlendOperationMax;default:return MTLBlendOperationAdd;}};attachment.rgbBlendOperation=equation(gl_.equation_rgb);attachment.alphaBlendOperation=equation(gl_.equation_alpha);attachment.writeMask=color_write && pixel_draw_.kind!=3?((state_.color_mask&1U?MTLColorWriteMaskRed:MTLColorWriteMaskNone)|(state_.color_mask&2U?MTLColorWriteMaskGreen:MTLColorWriteMaskNone)|(state_.color_mask&4U?MTLColorWriteMaskBlue:MTLColorWriteMaskNone)|(state_.color_mask&8U?MTLColorWriteMaskAlpha:MTLColorWriteMaskNone)):MTLColorWriteMaskNone;
        NSError* e=nil;auto p=[device_ newRenderPipelineStateWithDescriptor:desc error:&e];if(!p)throw std::runtime_error(std::string("Metal GL pipeline: ")+e.localizedDescription.UTF8String);gl_pipelines_.put(key,p);return p;
    }
    MTLScissorRect scissor(bool enabled,unsigned width=0,unsigned height=0){
        const auto clip_width=width?width:width_,clip_height=height?height:height_;
        if(!enabled)return {0,0,clip_width,clip_height};
        const auto& r=state_.scissor;const auto x=std::clamp<std::int64_t>(r[0],0,clip_width),y=std::clamp<std::int64_t>(r[1],0,clip_height);
        const auto right=std::clamp<std::int64_t>(static_cast<std::int64_t>(r[0])+r[2],x,clip_width),top=std::clamp<std::int64_t>(static_cast<std::int64_t>(r[1])+r[3],y,clip_height);
        return {static_cast<NSUInteger>(x),static_cast<NSUInteger>(clip_height-top),static_cast<NSUInteger>(right-x),static_cast<NSUInteger>(top-y)};
    }
    void draw(std::span<const Vertex> vertices,MTLPrimitiveType primitive,bool clearing=false,unsigned clear_mask=0,const FixedGraphicsDraw* fixed=nullptr){
        id<MTLTexture> render_color=fixed_targets_set_?[&]{auto view=fixed_color_;view.level=0;view.levels=view.resource->desc.levels;view.slice=0;view.slices=view.resource->desc.layers;return metal_shader_texture(view);}():(state_.draw_buffer==0x404?front_:color_);
        id<MTLTexture> render_depth=fixed_targets_set_?(fixed_depth_.resource?metal_resource(fixed_depth_.resource).texture:nil):depth_;
        const unsigned target_width=fixed_targets_set_?std::max(1U,fixed_color_.resource->desc.width>>fixed_color_.level):width_;
        const unsigned target_height=fixed_targets_set_?std::max(1U,fixed_color_.resource->desc.height>>fixed_color_.level):height_;
        if((fixed?fixed->vertices.empty():vertices.empty()) || (!clearing && primitive==MTLPrimitiveTypeTriangle && state_.enabled.contains(0xb44) && state_.cull_face==0x408))return;const auto clip=scissor(state_.enabled.contains(0xc11),target_width,target_height);if(!clip.width || !clip.height)return;
        if(!clearing && (!state_.viewport[2] || !state_.viewport[3]))return;
        auto p=pipeline(clearing,!clearing || (clear_mask&0x4000),fixed!=nullptr,render_color.pixelFormat,render_depth?render_depth.pixelFormat:MTLPixelFormatInvalid,static_cast<unsigned>(render_color.sampleCount));
        const auto vertex_bytes=fixed?fixed->vertices.size_bytes():vertices.size_bytes();const void* vertex_data=fixed?static_cast<const void*>(fixed->vertices.data()):vertices.data();
        auto lease=reserve_gpu_memory(vertex_bytes+(fixed?fixed->indices.size_bytes():0));auto buffer=[device_ newBufferWithBytes:vertex_data length:vertex_bytes options:MTLResourceStorageModeShared];if(!buffer)throw std::bad_alloc{};
        id<MTLBuffer> indices=nil;if(fixed && !fixed->indices.empty()){indices=[device_ newBufferWithBytes:fixed->indices.data() length:fixed->indices.size_bytes() options:MTLResourceStorageModeShared];if(!indices)throw std::bad_alloc{};}
        auto depth=[MTLDepthStencilDescriptor new];depth.depthCompareFunction=clearing?MTLCompareFunctionAlways:state_.enabled.contains(0xb71)?static_cast<MTLCompareFunction>(state_.depth_func-0x200):MTLCompareFunctionAlways;depth.depthWriteEnabled=clearing?((clear_mask&0x100) && state_.depth_write):(state_.enabled.contains(0xb71) && state_.depth_write);
        gl_stencil(depth,clearing,clear_mask);if(pixel_draw_.kind==3 || pixel_draw_.kind==4)pixel_depth_stencil_state(depth);auto ds=cached_depth_state(depth);if(!ds)throw std::bad_alloc{};
        begin_commands(true,"lease");pending_leases_.push_back(std::move(lease));
        auto pass=[MTLRenderPassDescriptor renderPassDescriptor];pass.colorAttachments[0].texture=render_color;pass.colorAttachments[0].loadAction=MTLLoadActionLoad;pass.colorAttachments[0].storeAction=MTLStoreActionStore;pass.depthAttachment.texture=render_depth;pass.depthAttachment.loadAction=MTLLoadActionLoad;pass.depthAttachment.storeAction=MTLStoreActionStore;pass.stencilAttachment.texture=render_depth.pixelFormat==MTLPixelFormatDepth32Float_Stencil8?render_depth:nil;pass.stencilAttachment.loadAction=MTLLoadActionLoad;pass.stencilAttachment.storeAction=MTLStoreActionStore;
        if(fixed_targets_set_){pass.colorAttachments[0].level=fixed_color_.level;pass.colorAttachments[0].slice=fixed_color_.slice;graphics_pending_.push_back(fixed_color_.resource);if(fixed_depth_.resource){pass.depthAttachment.level=pass.stencilAttachment.level=fixed_depth_.level;pass.depthAttachment.slice=pass.stencilAttachment.slice=fixed_depth_.slice;graphics_pending_.push_back(fixed_depth_.resource);}}
        if(!clearing && fixed_visibility_){pass.visibilityResultBuffer=metal_resource(fixed_visibility_).buffer;graphics_pending_.push_back(fixed_visibility_);}
        auto enc=[commands_ renderCommandEncoderWithDescriptor:pass];MetalEncoderScope enc_scope{enc};[enc setRenderPipelineState:p];[enc setDepthStencilState:ds];[enc setStencilReferenceValue:clearing?state_.stencil.clear:fixed_targets_set_?(fixed_stencil_[1]&255):state_.stencil.reference];[enc setScissorRect:clip];
        {const auto& k=gl_.blend_color;[enc setBlendColorRed:k[0] green:k[1] blue:k[2] alpha:k[3]];}
        if(!clearing && fixed_visibility_)[enc setVisibilityResultMode:MTLVisibilityResultModeCounting offset:fixed_visibility_offset_];
        const auto& v=state_.viewport;[enc setViewport:clearing?MTLViewport{0,0,static_cast<double>(target_width),static_cast<double>(target_height),0,1}:MTLViewport{static_cast<double>(v[0]),static_cast<double>(target_height)-v[1]-v[3],static_cast<double>(v[2]),static_cast<double>(v[3]),state_.depth_range[0],state_.depth_range[1]}];
        [enc setCullMode:state_.enabled.contains(0xb44)&&!clearing?(state_.cull_face==0x404?MTLCullModeFront:MTLCullModeBack):MTLCullModeNone];[enc setFrontFacingWinding:state_.front_face==0x901?MTLWindingCounterClockwise:MTLWindingClockwise];
        if(!clearing && primitive==MTLPrimitiveTypeTriangle && state_.enabled.contains(0x8037))[enc setDepthBias:state_.polygon_offset[1] slopeScale:state_.polygon_offset[0] clamp:0];
        if(fixed){[enc setVertexBuffer:buffer offset:0 atIndex:0];[enc setVertexBytes:fixed->transforms.data() length:sizeof(fixed->transforms) atIndex:1];[enc setVertexBytes:fixed->viewport_size.data() length:sizeof(fixed->viewport_size) atIndex:2];}
        else {
        const auto m=clearing?identity():multiply(matrices_[1].back(),matrices_[0].back());[enc setVertexBuffer:buffer offset:0 atIndex:0];[enc setVertexBytes:m.data() length:sizeof(m) atIndex:1];
        [enc setVertexBytes:matrices_[0].back().data() length:sizeof(Matrix) atIndex:2];
        const auto normal=normal_matrix(matrices_[0].back());[enc setVertexBytes:normal.data() length:sizeof(normal) atIndex:3];
        unsigned light_mask=0;for(unsigned i=0;i<8;++i)if(state_.enabled.contains(0x4000+i))light_mask|=1U<<i;
        const Vec lighting_flags{!clearing && state_.enabled.contains(0xb50)?1.F:0.F,state_.enabled.contains(0xba1)?1.F:0.F,static_cast<float>(light_mask),0};
        // 第 9 項傳光照模型：ambient＝全域環境光，spot.x／z＝區域觀察者與分離鏡面色。
        std::array<Light,9> lights{};std::copy(state_.lights.begin(),state_.lights.end(),lights.begin());
        lights[8].ambient=state_.light_model_ambient;lights[8].spot={state_.light_model_local?1.F:0.F,state_.light_model_two_side?1.F:0.F,state_.light_model_color_control==0x81fa?1.F:0.F,0};
        [enc setVertexBytes:lights.data() length:sizeof(lights) atIndex:4];[enc setVertexBytes:lighting_flags.data() length:sizeof(lighting_flags) atIndex:5];
        const float point_size=std::clamp(std::round(state_.point_size),1.F,64.F);[enc setVertexBytes:&point_size length:sizeof(point_size) atIndex:6];
        // glClear 也以全畫面三角形經過此路徑，依規格不受使用者剪裁面影響。
        const auto clip_planes=clip_uniform(clearing);[enc setVertexBytes:clip_planes.data() length:sizeof(clip_planes) atIndex:7];
        }
        const auto& fog=state_.fog;const std::array<Vec,2> fog_uniform{{fog.color,{fog.density,fog.start,fog.end,!clearing && state_.enabled.contains(0xb60)?static_cast<float>(fog.mode):0}}};
        [enc setFragmentBytes:fog_uniform.data() length:sizeof(fog_uniform) atIndex:1];
        const auto stipple_state=stipple_uniform(primitive,clearing);[enc setFragmentBytes:stipple_state.data() length:sizeof(stipple_state) atIndex:3];
        if(pixel_draw_.kind){[enc setFragmentTexture:pixel_draw_.image atIndex:1];[enc setFragmentBytes:pixel_draw_.params.data() length:sizeof(pixel_draw_.params) atIndex:4];}
        if(logic_active(clearing,fixed!=nullptr)){const std::uint32_t code=state_.logic_op-0x1500;[enc setFragmentBytes:&code length:sizeof(code) atIndex:5];}
        const bool texture_1d=!state_.enabled.contains(0xde1) && state_.enabled.contains(0xde0);
        unsigned enabled=0;auto& t=*bound_texture(texture_1d?0xde0U:0xde1U);auto default_sampler=[MTLSamplerDescriptor new];[enc setFragmentTexture:textures_.at(UINT32_MAX).native atIndex:0];[enc setFragmentSamplerState:cached_sampler_state(default_sampler) atIndex:0];
        if(!clearing && (state_.enabled.contains(0xde1) || texture_1d)){
            // 依 MAX_LEVEL 檢查實際 mip 完整度；單層 D3D 紋理也能使用 mip filter。
            enabled=1;auto sampler=[MTLSamplerDescriptor new];sampler.maxAnisotropy=t.anisotropy;sampler.minFilter=t.min==0x2600 || t.min==0x2700 || t.min==0x2702?MTLSamplerMinMagFilterNearest:MTLSamplerMinMagFilterLinear;sampler.mipFilter=t.min<=0x2601?MTLSamplerMipFilterNotMipmapped:t.min<=0x2701?MTLSamplerMipFilterNearest:MTLSamplerMipFilterLinear;auto texture=fixed_targets_set_ && fixed_texture_.resource?metal_shader_texture(fixed_texture_):t.native;unsigned mip_levels=0;if(fixed_targets_set_ && fixed_texture_.resource){mip_levels=fixed_texture_.levels;graphics_pending_.push_back(fixed_texture_.resource);}else while(t.formats.contains(mip_levels))++mip_levels;sampler.lodMaxClamp=mip_levels?static_cast<float>(std::min(t.max_level,mip_levels-1)):0;gl_sampler_detail(sampler,t);sampler.magFilter=t.mag==0x2600?MTLSamplerMinMagFilterNearest:MTLSamplerMinMagFilterLinear;sampler.sAddressMode=address_mode(t.s);sampler.tAddressMode=texture_1d?MTLSamplerAddressModeClampToEdge:address_mode(t.t);
            const unsigned required=texture?std::min(t.max_level,static_cast<unsigned>(texture.mipmapLevelCount-1))+1:0;id<MTLTexture> sampled=(texture && (t.min<=0x2601 || mip_levels>=required))?texture:textures_.at(UINT32_MAX).native;
            // MAX_LEVEL 限制資源可見的 mip 範圍，而不只是 sampler LOD；各向異性 footprint 不得讀到未定義層。
            if(sampled==texture && required<texture.mipmapLevelCount){sampled=[texture newTextureViewWithPixelFormat:texture.pixelFormat textureType:MTLTextureType2D levels:NSMakeRange(0,required) slices:NSMakeRange(0,1)];if(!sampled)throw std::runtime_error("Metal mip view 建立失敗");}
            [enc setFragmentTexture:sampled atIndex:0];if(fixed_targets_set_ && fixed_sampler_){[enc setFragmentSamplerState:dynamic_cast<MetalSampler&>(*fixed_sampler_).sampler atIndex:0];graphics_pending_.push_back(fixed_sampler_);}else [enc setFragmentSamplerState:cached_sampler_state(sampler) atIndex:0];
        }
        auto color_op=state_.texture_color_op,alpha_op=state_.texture_alpha_op;const auto& environment=state_.environments[gl_.active_texture];
        if(environment.mode){const auto format=t.formats.contains(0)?t.formats.at(0):0;const bool alpha=format==4 || format==0x1908 || format==0x8058 || format==0x881a || format==0x8814;
            color_op=environment.mode==0x1e01?2:environment.mode==0x2101?5:environment.mode==0xbe2?6:environment.mode==0x104?7:4;
            alpha_op=environment.mode==0x2101?3:environment.mode==0x1e01?(alpha?2:3):4;}
        const std::array<Vec,2> fragment_state{{environment.color,{!clearing && state_.enabled.contains(0xbc0)?static_cast<float>(state_.alpha_func):0.F,state_.alpha_ref,0,0}}};
        [enc setFragmentBytes:fragment_state.data() length:sizeof(fragment_state) atIndex:2];
        if(!clearing && !environment.mode && state_.texture_combine_enabled)enabled|=2U;
        const std::array<unsigned,4> texture_mode{enabled,color_op,alpha_op,environment.mode?0U:state_.texture_arguments};[enc setFragmentBytes:texture_mode.data() length:sizeof(texture_mode) atIndex:0];if(indices)[enc drawIndexedPrimitives:primitive indexCount:fixed->indices.size() indexType:MTLIndexTypeUInt32 indexBuffer:indices indexBufferOffset:0];
        else [enc drawPrimitives:primitive vertexStart:0 vertexCount:fixed?fixed->vertices.size():vertices.size()];enc_scope.end();++draws_;if(++pending_>=128)flush(false);
    }
    void end_primitive(){
        // 選取／回饋模式不繪製，改在 CPU 端裁切並產生命中或回饋記號。
        if(state_.render_mode!=0x1c00){feedback_primitive();return;}
        std::vector<Vertex> expanded;MTLPrimitiveType type=MTLPrimitiveTypeTriangle;
        const auto add=[&](std::size_t i){expanded.push_back(vertices_[i]);};
        switch(primitive_){
        case 0:type=MTLPrimitiveTypePoint;expanded=vertices_;break;
        case 1:type=MTLPrimitiveTypeLine;expanded.assign(vertices_.begin(),vertices_.begin()+static_cast<std::ptrdiff_t>(vertices_.size()/2*2));break;
        case 2:case 3:type=MTLPrimitiveTypeLine;for(std::size_t i=1;i<vertices_.size();++i){add(i-1);add(i);}if(primitive_==2 && vertices_.size()>1){add(vertices_.size()-1);add(0);}break;
        case 4:expanded.assign(vertices_.begin(),vertices_.begin()+static_cast<std::ptrdiff_t>(vertices_.size()/3*3));break;
        case 5:for(std::size_t i=2;i<vertices_.size();++i){add(i%2?i-1:i-2);add(i%2?i-2:i-1);add(i);}break;
        case 6:case 9:for(std::size_t i=2;i<vertices_.size();++i){add(0);add(i-1);add(i);}break;
        case 7:for(std::size_t i=0;i+3<vertices_.size();i+=4){add(i);add(i+1);add(i+2);add(i);add(i+2);add(i+3);}break;
        case 8:for(std::size_t i=0;i+3<vertices_.size();i+=2){add(i);add(i+1);add(i+3);add(i);add(i+3);add(i+2);}break;
        default:error(0x500);break;
        }
        if(type==MTLPrimitiveTypeLine && state_.enabled.contains(0xb24))line_stipple_counters(expanded,primitive_==1);
        draw(expanded,type);vertices_.clear();
    }
    static unsigned unit(unsigned type){switch(type){case 0x1400:case 0x1401:return 1;case 0x1402:case 0x1403:return 2;case 0x1404:case 0x1405:case 0x1406:return 4;case 0x140a:return 8;default:throw std::invalid_argument("GL scalar type");}}
    static double number(std::span<const std::uint8_t> b,std::size_t at,unsigned type){const auto size=unit(type);if(at>b.size() || size>b.size()-at)throw std::invalid_argument("GL scalar bounds");std::uint64_t n=0;std::memcpy(&n,b.data()+at,size);switch(type){case 0x1400:return static_cast<std::int8_t>(n);case 0x1401:return static_cast<std::uint8_t>(n);case 0x1402:return static_cast<std::int16_t>(n);case 0x1403:return static_cast<std::uint16_t>(n);case 0x1404:return static_cast<std::int32_t>(n);case 0x1405:return static_cast<std::uint32_t>(n);case 0x1406:return std::bit_cast<float>(static_cast<std::uint32_t>(n));default:return std::bit_cast<double>(n);}}
    void vertex(Vec position){if(!begun_){error(0x502);return;}if(vertices_.size()>=1048576)throw std::bad_alloc{};Vec source=state_.texcoord;if(state_.texgen_mask)apply_texgen(position,source);Vec tex{};for(unsigned r=0;r<4;++r)for(unsigned k=0;k<4;++k)tex[r]+=matrices_[2].back()[k*4+r]*source[k];const auto& material=state_.materials[0];vertices_.push_back({position,state_.color,tex,state_.normal,material.ambient,material.diffuse,material.specular,material.emission,material.shininess});}
    // glColorMaterial 指定的面與參數追蹤目前色彩；被追蹤的參數不受 glMaterial 改寫。
    bool color_tracked(unsigned face,unsigned parameter)const{
        if(!state_.enabled.contains(0xb57) || (state_.color_material_face!=0x408 && state_.color_material_face!=0x404+face))return false;
        const auto mode=state_.color_material_mode;return mode==parameter || (mode==0x1602 && (parameter==0x1200 || parameter==0x1201));
    }
    void track_color(){if(!state_.enabled.contains(0xb57))return;auto color=state_.color;for(auto& c:color)c=std::clamp(c,0.F,1.F);
        for(unsigned face=0;face<2;++face){auto& material=state_.materials[face];
            if(color_tracked(face,0x1200))material.ambient=color;if(color_tracked(face,0x1201))material.diffuse=color;
            if(color_tracked(face,0x1202))material.specular=color;if(color_tracked(face,0x1600))material.emission=color;}}
    // GL 1.1 §2.12：物件座標經模型視圖、投影變換後做剪裁測試，再以視埠與深度範圍換算；顏色與紋理座標取目前值。
    void raster_position(Vec object){
        const auto eye=transform(matrices_[0].back(),object);const auto clip=transform(matrices_[1].back(),eye);const auto w=clip[3];
        state_.raster_valid=w>0 && std::abs(clip[0])<=w && std::abs(clip[1])<=w && std::abs(clip[2])<=w;
        // 光柵位置也依已啟用的使用者剪裁面（眼座標）判斷是否有效。
        for(unsigned i=0;i<8 && state_.raster_valid;++i)if(state_.enabled.contains(0x3000+i)){const auto& p=state_.clip_planes[i];if(p[0]*eye[0]+p[1]*eye[1]+p[2]*eye[2]+p[3]*eye[3]<0)state_.raster_valid=false;}
        if(!state_.raster_valid)return;
        const auto& v=state_.viewport;const auto& range=state_.depth_range;
        state_.raster_position={static_cast<float>((clip[0]/w+1)*v[2]/2+v[0]),static_cast<float>((clip[1]/w+1)*v[3]/2+v[1]),static_cast<float>((range[1]-range[0])/2*(clip[2]/w)+(range[0]+range[1])/2),w};
        const double scale=eye[3]!=0?1.0/eye[3]:1.0;state_.raster_distance=std::sqrt(eye[0]*eye[0]*scale*scale+eye[1]*eye[1]*scale*scale+eye[2]*eye[2]*scale*scale);
        state_.raster_color=state_.color;state_.raster_index=state_.current_index;{Vec source=state_.texcoord;if(state_.texgen_mask)apply_texgen(object,source);state_.raster_texcoord=transform(matrices_[2].back(),source);}
        if(state_.render_mode==0x1c02)raster_feedback(0);
    }
    // GL 1.1 §3.6.4 glBitmap：位元 1 的位置產生片段（光柵色彩與紋理座標，照常經過 alpha／模板／深度測試與混色），左下角為光柵位置減 xorig／yorig 取整；
    // 光柵位置無效時不繪製也不前進，之後依 xmove／ymove 前進。資料依目前解包設定讀取；顯示清單內的記錄已在編譯時解包（a[7] 為 canonical 標記）。
    static constexpr std::uint64_t canonical_bitmap=0x43414e4f4e424d50ULL;
    std::vector<std::uint8_t> bitmap_bits(std::span<const std::uint64_t> a,std::span<const std::uint8_t> data,unsigned width,unsigned height){
        const bool canonical=a.size()>7 && a[7]==canonical_bitmap;
        const auto value=[&](unsigned name){const auto it=pixel_.find(name);return it==pixel_.end()?0:it->second;};
        const unsigned lsb=canonical?0U:static_cast<unsigned>(value(0xcf1)),row=canonical?width:(value(0xcf2)>0?static_cast<unsigned>(value(0xcf2)):width);
        const std::size_t skip_rows=canonical?0U:static_cast<std::size_t>(std::max(0,value(0xcf3))),skip_pixels=canonical?0U:static_cast<std::size_t>(std::max(0,value(0xcf4)));
        const std::size_t align=canonical?1U:static_cast<std::size_t>(std::max(1,value(0xcf5)));const std::size_t stride=((row+7)/8+align-1)/align*align;
        std::vector<std::uint8_t> bits(static_cast<std::size_t>(width)*height);
        for(std::size_t y=0;y<height;++y)for(std::size_t x=0;x<width;++x){
            const auto bit=skip_pixels+x;const auto at=(skip_rows+y)*stride+bit/8;if(at>=data.size())throw std::invalid_argument("bitmap bounds");
            bits[y*width+x]=static_cast<std::uint8_t>((data[at]>>(lsb?bit%8:7-bit%8))&1U);
        }
        return bits;
    }
    // 顯示清單記錄 glBitmap 時改存緊密排列（MSB 先、每列位元組對齊）的位元，回放不受之後的解包設定影響。
    std::pair<std::vector<std::uint64_t>,std::vector<std::uint8_t>> bitmap_record(std::span<const std::uint64_t> a,std::span<const std::uint8_t> data){
        std::vector<std::uint64_t> args(std::max<std::size_t>(a.size(),8));std::copy(a.begin(),a.end(),args.begin());
        const auto width=static_cast<std::int32_t>(static_cast<unsigned>(a[0])),height=static_cast<std::int32_t>(static_cast<unsigned>(a[1]));
        if(width<=0 || height<=0 || data.empty())return {{a.begin(),a.end()},{data.begin(),data.end()}};
        const auto bits=bitmap_bits(a,data,static_cast<unsigned>(width),static_cast<unsigned>(height));const auto stride=(static_cast<std::size_t>(width)+7)/8;
        std::vector<std::uint8_t> packed(stride*static_cast<std::size_t>(height));
        for(std::size_t y=0;y<static_cast<std::size_t>(height);++y)for(std::size_t x=0;x<static_cast<std::size_t>(width);++x)if(bits[y*static_cast<std::size_t>(width)+x])packed[y*stride+x/8]|=static_cast<std::uint8_t>(0x80U>>(x%8));
        args[7]=canonical_bitmap;return {std::move(args),std::move(packed)};
    }
    void gl_bitmap(std::span<const std::uint64_t> a,std::span<const std::uint8_t> data){
        const auto width=static_cast<std::int32_t>(static_cast<unsigned>(a[0])),height=static_cast<std::int32_t>(static_cast<unsigned>(a[1]));
        const auto f=[&](unsigned i){return std::bit_cast<float>(static_cast<unsigned>(a[i]));};
        if(width<0 || height<0){error(0x501);return;}if(begun_){error(0x502);return;}if(!state_.raster_valid)return;
        if(state_.render_mode!=0x1c00)raster_feedback(0x0704);
        else if(width && height && !data.empty()){
            const auto bits=bitmap_bits(a,data,static_cast<unsigned>(width),static_cast<unsigned>(height));
            const double x0=std::floor(state_.raster_position[0]-f(2)),y0=std::floor(state_.raster_position[1]-f(3));
            // 位元圖片段只受光柵位置是否有效影響，不經視埠與使用者剪裁面裁切（metal_pixel_transfer.inc 的 window_space）。
            window_space([&](const auto& clip){
                for(std::size_t y=0;y<static_cast<std::size_t>(height);++y)for(std::size_t x=0;x<static_cast<std::size_t>(width);++x){
                    if(!bits[y*static_cast<std::size_t>(width)+x])continue;const double px=x0+static_cast<double>(x),py=y0+static_cast<double>(y);
                    const auto a0=clip(px,py),a1=clip(px+1,py),a2=clip(px+1,py+1),a3=clip(px,py+1);vertex(a0);vertex(a1);vertex(a2);vertex(a0);vertex(a2);vertex(a3);
                }
            });
        }
        state_.raster_position[0]+=f(4);state_.raster_position[1]+=f(5);
    }
    void array_vertex(unsigned i){
        for(unsigned index:{1U,2U,3U,0U}){const auto& a=arrays_[index];if(!a.enabled)continue;Vec value{0,0,0,1};for(int c=0;c<a.size;++c){auto n=number(a.bytes,(static_cast<std::size_t>(i)*static_cast<unsigned>(a.size)+static_cast<unsigned>(c))*unit(a.type),a.type);if((index==1 || index==2) && a.type!=0x1406 && a.type!=0x140a){const auto bits=unit(a.type)*8;const bool sign=(a.type&1)==0;n=std::max(-1.,n/(sign?std::pow(2.,bits-1)-1:std::pow(2.,bits)-1));}value[static_cast<unsigned>(c)]=static_cast<float>(n);}if(index==0)vertex(value);else if(index==1)state_.normal=value;else if(index==2){state_.color=value;track_color();}else state_.texcoord=value;}
    }
    std::pair<std::size_t,std::size_t> pixel_layout(unsigned width,unsigned components,bool pack){const auto base=pack?0xd00U:0xcf0U;const auto align=static_cast<unsigned>(pixel_[base+5]);const auto row=pixel_[base+2]?static_cast<unsigned>(pixel_[base+2]):width;const auto stride=(static_cast<std::size_t>(row)*components+align-1)/align*align;return {stride,static_cast<std::size_t>(pixel_[base+3])*stride+static_cast<std::size_t>(pixel_[base+4])*components};}
    void query(GlOperation op,unsigned pname,std::span<std::uint8_t> out){
        std::vector<double> values;const auto vector=[&](const auto& v){for(auto x:v)values.push_back(x);};
        if(pname==0x84ff)values={16};
        else if(pname==0x8b4d || pname==0x8872 || pname==0x8b4c)values={32};
        else if(pname==0x8869)values={16};else if(pname==0x8cdf || pname==0x8824)values={8};
        else if(pname==0x8b8d)values={static_cast<double>(gl_.program)};
        else if(pname==0x8894 || pname==0x8895 || pname==0x8f36 || pname==0x8f37 || pname==0x8a28){const auto buffer=gl_buffer(pname==0x8894?0x8892:pname==0x8895?0x8893:pname==0x8a28?0x8a11:pname);values={static_cast<double>(buffer?buffer->name:0)};}
        else if(pname==0x85b5)values={static_cast<double>(gl_.vertex_array)};
        else if(pname==0x84e0)values={static_cast<double>(0x84c0+gl_.active_texture)};
        else if(pname==0x821b)values={1};else if(pname==0x821c)values={1};else if(pname==0x821d){std::istringstream list(gl_extensions());std::string name;double count=0;while(list>>name)++count;values={count};}
        // framebuffer 物件、樣本數與混色常數。
        else if(pname==0x8d57)values={static_cast<double>(gl_max_samples())};else if(pname==0x84e8)values={16384};else if(pname==0x8ca7)values={static_cast<double>(gl_.renderbuffer)};
        else if(pname==0x8ca6)values={static_cast<double>(gl_.draw_framebuffer)};else if(pname==0x8caa)values={static_cast<double>(gl_.read_framebuffer)};
        else if(pname==0x80a9 || pname==0x80a8){const auto samples=gl_framebuffer_samples(false);values={pname==0x80a8?(samples>1?1.:0.):static_cast<double>(samples>1?samples:0)};}
        else if(pname==0x8005)vector(gl_.blend_color);else if(pname==0x8009)values={static_cast<double>(gl_.equation_rgb)};else if(pname==0x883d)values={static_cast<double>(gl_.equation_alpha)};
        else if(pname==0x80c8)values={static_cast<double>(state_.blend_dst)};else if(pname==0x80c9)values={static_cast<double>(state_.blend_src)};
        else if(pname==0x80ca)values={static_cast<double>(gl_.dst_alpha)};else if(pname==0x80cb)values={static_cast<double>(gl_.src_alpha)};
        else if(pname>=0xba6 && pname<=0xba8)vector(matrices_[pname-0xba6].back());
        else if(pname==0xba2)vector(state_.viewport);else if(pname==0xc10)vector(state_.scissor);else if(pname==0xb00)vector(state_.color);else if(pname==0xb03)vector(state_.texcoord);else if(pname==0xc22)vector(state_.clear);
        else if(pname==0xc01)values={static_cast<double>(state_.draw_buffer)};else if(pname==0xc02)values={static_cast<double>(state_.read_buffer)};else if(pname==0xc32)values={1};else if(pname==0xb54)values={0x1d01};else if(pname==0xbe0)values={static_cast<double>(state_.blend_dst)};else if(pname==0xbe1)values={static_cast<double>(state_.blend_src)};
        else if(pname==0xba0)values={static_cast<double>(state_.matrix_mode)};else if(pname==0x8068)values={static_cast<double>(state_.binding_1d)};else if(pname==0x8069)values={static_cast<double>(state_.binding)};
        else if(pname==0xb45)values={static_cast<double>(state_.cull_face)};else if(pname==0xb46)values={static_cast<double>(state_.front_face)};else if(pname==0xb70)vector(state_.depth_range);
        else if(pname==0xc23)values={state_.color_mask&1U?1.:0.,state_.color_mask&2U?1.:0.,state_.color_mask&4U?1.:0.,state_.color_mask&8U?1.:0.};
        else if(pname==0xb21)values={state_.line_width};else if(pname==0x846e || pname==0xb22)values={1,1};else if(pname==0xb23)values={0};
        else if(pname==0xb11)values={state_.point_size};else if(pname==0x846d)values={1,64};else if(pname==0xb12)values={1,1};else if(pname==0xb13)values={0};
        // 本後端的像素格式為 RGBA；索引遮罩仍須完整保存、查詢與還原，且不影響 RGBA 寫入。
        else if(pname==0xc21)values={static_cast<double>(state_.index_mask)};
        else if(pname==0x8642)values={state_.enabled.contains(pname)?1.:0.};
        else if(pname==0x8038 || pname==0x2a00)values={state_.polygon_offset[pname==0x8038?0:1]};
        else if(const auto transfer=pixel_transfer_query(pname))values.assign(transfer->begin(),transfer->end());
        else if(const auto accumulated=accumulation_query(pname))values.assign(accumulated->begin(),accumulated->end());
        else if(pname==0xd16)values={state_.pixel_zoom[0]};else if(pname==0xd17)values={state_.pixel_zoom[1]};else if(pname==0xc40)values={static_cast<double>(state_.render_mode)};
        else if(pname==0xb72)values={state_.depth_write?1.:0.};else if(pname==0xb73)values={state_.depth_clear};else if(pname==0xb74)values={static_cast<double>(state_.depth_func)};
        else if(pname>=0xb91 && pname<=0xb98){const auto& st=state_.stencil;const std::array values_by_name{st.clear,st.function,st.read_mask,st.fail,st.depth_fail,st.pass,st.reference,st.write_mask};values={static_cast<double>(std::bit_cast<std::int32_t>(values_by_name[pname-0xb91]))};}
        else if(pname==0xbc1)values={static_cast<double>(state_.alpha_func)};else if(pname==0xbc2)values={state_.alpha_ref};
        else if(pname==0xd33)values={16384};else if(pname==0xd50 || pname==0xd51 || pname==0xd52 || pname==0xd53)values={8};else if(pname==0xd56)values={32};else if(pname==0xd57)values={gl_.draw_framebuffer?0.:8.};
        else if(pname>=0xba3 && pname<=0xba5)values={static_cast<double>(matrices_[pname-0xba3].size())};
        else if(pname==0xd36)values={32};else if(pname==0xd38 || pname==0xd39)values={2};else if(pname==0xd3a)values={16384,16384};
        else if(pixel_.contains(pname))values={static_cast<double>(pixel_[pname])};
        else if(toggle_cap(pname))values={state_.enabled.contains(pname)?1.:0.};
        else if(pname==0xd30)values={static_cast<double>(gl_max_eval_order)};else if(pname==0xb25)values={static_cast<double>(state_.line_stipple_pattern)};else if(pname==0xb26)values={static_cast<double>(state_.line_stipple_factor)};else if(pname==0xd32)values={static_cast<double>(max_clip_planes)};
        else if(pname==0xd37)values={static_cast<double>(max_name_stack_depth)};else if(pname==0xd70)values={static_cast<double>(select_.names.size())};
        else if(pname==0xdf1)values={static_cast<double>(feedback_.size)};else if(pname==0xdf2)values={static_cast<double>(feedback_.type)};else if(pname==0xdf4)values={static_cast<double>(select_.size)};
        else if(pname==0xdd0)values={state_.grid1[1],state_.grid1[2]};else if(pname==0xdd1)values={state_.grid1[0]};
        else if(pname==0xdd2)values={state_.grid2[1],state_.grid2[2],state_.grid2[4],state_.grid2[5]};else if(pname==0xdd3)values={state_.grid2[0],state_.grid2[3]};
        else if(pname==0xb02){values={state_.normal[0],state_.normal[1],state_.normal[2]};}
        else if(pname==0xd31)values={8};else if(pname==0xb53)vector(state_.light_model_ambient);
        else if(pname==0xb51)values={state_.light_model_local?1.:0.};else if(pname==0xb52)values={state_.light_model_two_side?1.:0.};else if(pname==0x81f8)values={static_cast<double>(state_.light_model_color_control)};
        else if(pname==0xb55)values={static_cast<double>(state_.color_material_face)};else if(pname==0xb56)values={static_cast<double>(state_.color_material_mode)};
        else if(pname==0xb01)values={state_.current_index};else if(pname==0xb43)values={state_.edge_flag?1.:0.};else if(pname==0xc20)values={state_.clear_index};else if(pname==0xb32)values={static_cast<double>(state_.list_base)};
        else if(pname==0xb07)vector(state_.raster_position);else if(pname==0xb08)values={state_.raster_valid?1.:0.};else if(pname==0xb09)values={state_.raster_distance};
        else if(pname==0xb04)vector(state_.raster_color);else if(pname==0xb05)values={state_.raster_index};else if(pname==0xb06)vector(state_.raster_texcoord);
        else if(pname==0xb66)vector(state_.fog.color);
        else if(pname==0xb61)values={state_.fog.index};else if(pname==0xb62)values={state_.fog.density};
        else if(pname==0xb63)values={state_.fog.start};else if(pname==0xb64)values={state_.fog.end};
        else if(pname==0xb65)values={static_cast<double>(state_.fog.mode)};else if(pname==0xc54)values={static_cast<double>(state_.fog_hint)};else if(pname==0xc50)values={static_cast<double>(state_.perspective_hint)};
        else {error(0x500);return;}
        const unsigned size=op==GlOperation::GetDoublev?8:op==GlOperation::GetBooleanv?1:4;if(values.size()*size>out.size())throw std::invalid_argument("GL query bounds");
        for(std::size_t i=0;i<values.size();++i){const auto n=values[i];std::uint64_t value=0;if(op==GlOperation::GetDoublev)value=std::bit_cast<std::uint64_t>(n);else if(op==GlOperation::GetFloatv)value=std::bit_cast<std::uint32_t>(static_cast<float>(n));else if(op==GlOperation::GetBooleanv)value=n!=0;else if(pname==0xc21)value=state_.index_mask;else {const auto scaled=(pname==0xb00 || pname==0xc22 || pname==0xb80 || pname==0xb66 || pname==0xb53 || pname==0xb02 || pname==0xbc2 || pname==0xb04)?n*2147483647.:n;const auto safe=std::isfinite(scaled)?std::clamp(std::round(scaled),-2147483648.,2147483647.):0.;value=static_cast<std::uint32_t>(static_cast<std::int32_t>(safe));}std::memcpy(out.data()+i*size,&value,size);}
    }
public:
    MetalGl(void* view,unsigned w,unsigned h){@autoreleasepool{
        if(const char* value=std::getenv("X64ARM_METAL_IN_FLIGHT")){char* end=nullptr;const auto count=std::strtoul(value,&end,10);if(!*value || *end || count<1 || count>32)throw std::invalid_argument("X64ARM_METAL_IN_FLIGHT 必須為 1–32");flight_limit_=count;flight_explicit_=true;}
        device_=MTLCreateSystemDefaultDevice();if(!device_)throw std::runtime_error("無可用 Metal GPU");queue_=[device_ newCommandQueue];NSError* e=nil;library_=fixed_metal_library(device_,&e);if(!library_ || !queue_)throw std::runtime_error(std::string("Metal GL shader: ")+(e?e.localizedDescription.UTF8String:"queue unavailable"));
        auto d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:1 height:1 mipmapped:NO];d.storageMode=MTLStorageModeShared;d.usage=MTLTextureUsageShaderRead;Texture black;black.lease=reserve_gpu_memory(4);black.native=[device_ newTextureWithDescriptor:d];if(!black.native)throw std::bad_alloc{};const std::array<std::uint8_t,4> pixel{0,0,0,255};[black.native replaceRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:0 withBytes:pixel.data() bytesPerRow:4];textures_[UINT32_MAX]=std::move(black);
        pipeline(false);pipeline(true,false);
        drawable(view,w,h);
    }}
    ~MetalGl()override{if(shader_queue_)dispatch_sync(shader_queue_,^{});end_open_render();if(side_commands_){[side_commands_ commit];side_commands_=nil;}if(commands_){if(commands_gpu_work_)track_gpu_commands(commands_);[commands_ commit];[commands_ waitUntilCompleted];}for(const auto& flight:flights_)[flight.command waitUntilCompleted];finish_immediate_present();if(std::getenv("X64ARM_METAL_IMMUTABLE_STATE_CACHE"))std::fprintf(stderr,"[metal-state-cache] enabled=%u depth_hits=%llu depth_builds=%llu sampler_hits=%llu sampler_builds=%llu waits=%llu resource_waits=%llu wait_ns=%llu\n",immutable_state_cache_enabled()?1U:0U,static_cast<unsigned long long>(depth_state_hits_),static_cast<unsigned long long>(depth_state_builds_),static_cast<unsigned long long>(sampler_state_hits_),static_cast<unsigned long long>(sampler_state_builds_),static_cast<unsigned long long>(wait_count_),static_cast<unsigned long long>(resource_wait_count_),static_cast<unsigned long long>(wait_ns_));if(std::getenv("X64ARM_METAL_CONSTANT_UPLOAD_SNAPSHOT"))std::fprintf(stderr,"[metal-constant-upload] enabled=%u skips=%llu saved_bytes=%llu\n",MetalResource::constant_snapshot_enabled()?1U:0U,static_cast<unsigned long long>(constant_upload_skips_),static_cast<unsigned long long>(constant_upload_saved_bytes_));if(std::getenv("X64ARM_METAL_STREAM_OUTPUT_GPU"))std::fprintf(stderr,"[metal-stream-output] draws=%llu bytes=%llu\n",static_cast<unsigned long long>(stream_gpu_draws_),static_cast<unsigned long long>(stream_gpu_bytes_));detach();}
    void bind()override{if(view_ && view_.layer!=layer_)view_.layer=layer_;}
    void drawable(void* raw,unsigned w,unsigned h)override{@autoreleasepool{
        if(!w || !h || w>16384 || h>16384 || std::uint64_t{w}*h>64*1024*1024)throw std::bad_alloc{};
        if(w!=width_ || h!=height_){flush(true);finish_immediate_present();auto lease=reserve_gpu_memory(static_cast<std::size_t>(w)*h*16);auto d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:NO];d.storageMode=MTLStorageModeShared;d.usage=MTLTextureUsageRenderTarget|MTLTextureUsageShaderRead;auto color=[device_ newTextureWithDescriptor:d];auto front=[device_ newTextureWithDescriptor:d];d.pixelFormat=MTLPixelFormatDepth32Float_Stencil8;d.storageMode=MTLStorageModePrivate;d.usage=MTLTextureUsageRenderTarget;auto depth=[device_ newTextureWithDescriptor:d];if(!color || !front || !depth)throw std::bad_alloc{};
            if(!width_){state_.viewport={0,0,static_cast<int>(w),static_cast<int>(h)};state_.scissor=state_.viewport;}width_=w;height_=h;surface_=std::move(lease);color_=color;front_=front;depth_=depth;accum_=nil;accum_lease_.reset();present_scaler_reset(w,h);
            begin_commands();auto pass=[MTLRenderPassDescriptor renderPassDescriptor];pass.colorAttachments[0].texture=color_;pass.colorAttachments[0].loadAction=MTLLoadActionClear;pass.colorAttachments[0].storeAction=MTLStoreActionStore;pass.depthAttachment.texture=depth_;pass.depthAttachment.loadAction=MTLLoadActionClear;pass.depthAttachment.clearDepth=1;pass.depthAttachment.storeAction=MTLStoreActionStore;pass.stencilAttachment.texture=depth_;pass.stencilAttachment.loadAction=MTLLoadActionClear;pass.stencilAttachment.clearStencil=0;pass.stencilAttachment.storeAction=MTLStoreActionStore;auto enc=[commands_ renderCommandEncoderWithDescriptor:pass];MetalEncoderScope enc_scope{enc};enc_scope.end();
        }
        auto view=(__bridge NSView*)raw;if(view!=view_){finish_immediate_present();immediate_unavailable_=false;detach();if(view){view_=view;auto& use=metal_view_users[raw];if(!use.count){use.original=view.layer;use.wanted=view.wantsLayer;}++use.count;view.wantsLayer=YES;layer_=[CAMetalLayer layer];layer_.device=device_;layer_.pixelFormat=MTLPixelFormatBGRA8Unorm;layer_.framebufferOnly=NO;drawable_limit_=layer_.maximumDrawableCount>1?layer_.maximumDrawableCount-1:1;view.layer=layer_;if([view respondsToSelector:NSSelectorFromString(@"setOpenGLManaged:")])[view setValue:@YES forKey:@"openGLManaged"];}}
        if(layer_){layer_.drawableSize=CGSizeMake(w*present_scale_,h*present_scale_);layer_.displaySyncEnabled=interval_!=0 || interpolation_active_.load(std::memory_order_relaxed);}bind();
    }}
    bool graphics_present_ready()const noexcept override{
        // 畫面內插生效時由呈現執行緒送出兩張畫面；繪製端只在兩組快照都被占用時於 prepare 等待（背壓），這裡不另外擋。
        if(layer_ && (present_queue_active_.load(std::memory_order_acquire) || interpolation_active_.load(std::memory_order_acquire)))return true;
        const auto pending=drawables_acquired_.load(std::memory_order_relaxed)-drawables_presented_->load(std::memory_order_acquire);
        return !layer_ || !interval_ || pending<drawable_limit_;
    }
    // D3D11／D3D12 每次 Present 都會設定同步間隔：只有間隔改變時才收掉呈現執行緒。原本間隔為 1 時每幀都銷毀並重建排隊呈現器
    //（等前一幀上屏、重配快照貼圖、重開執行緒），垂直同步佇列形同無效。
    bool swap_interval(std::int32_t n)override{if(n<0 || n>1)return false;if(n!=interval_)finish_immediate_present();interval_=n;if(layer_)layer_.displaySyncEnabled=n!=0 || interpolation_active_.load(std::memory_order_relaxed);return true;}
    bool swap()override{@autoreleasepool{const auto request=timing_ && layer_?CACurrentMediaTime():0;metal_pass_trace_present();bind();if(layer_)raster_overlays(true);begin_commands();
        // 畫面內插：D3D9 與 OpenGL 直接呼叫 swap，沒有經過交換鏈呈現；在這裡把完成的畫面交給內插器（條件與交換鏈路徑相同）。
        if(!interpolation_fed_){
            interpolated_=nil;
            if(metal_frame_interpolation_wanted() && !external_upscaler_ && layer_){
                if(!interpolation_tried_){
                    interpolation_tried_=true;interpolation_=metal_frame_interpolation_create(device_,width_,height_,color_.pixelFormat);
                    if(interpolation_){finish_immediate_present();interpolation_active_.store(true,std::memory_order_release);layer_.displaySyncEnabled=YES;}
                }
                interpolation_drop_=interpolation_skip();
                if(interpolation_ && !interpolation_drop_)interpolated_=interpolation_->encode(commands_,color_);
            }
        }
        interpolation_fed_=false;
        auto front_copy=[commands_ blitCommandEncoder];MetalEncoderScope front_copy_scope{front_copy};[front_copy copyFromTexture:color_ sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(width_,height_,1) toTexture:front_ destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];front_copy_scope.end();if(layer_ && !interval_ && immediate_present_enabled() && !immediate_unavailable_ && (present_scale_==1 || upscaled_immediate_present()) && !interpolation_active_.load(std::memory_order_relaxed)){
            // 2 倍放大顯示也走立即呈現：先以 MetalFX 放大到 present_upscaled_，再複製到呈現用紋理（尺寸為放大後的大小）。
            // 原本放大模式由繪製執行緒自己取 drawable，畫面被壓在螢幕更新率、讀檔也受拖累（電馭叛客讀檔 72 對 19～29 秒）。X64ARM_METAL_UPSCALE_IMMEDIATE=0 關閉。
            if(!immediate_presenter_)try{immediate_presenter_=std::make_unique<MetalImmediatePresenter>(device_,layer_,width_*present_scale_,height_*present_scale_);}catch(const std::bad_alloc&){immediate_unavailable_=true;}
            if(immediate_presenter_){
                const auto index=immediate_presenter_->prepare();
                id<MTLTexture> shown=color_;unsigned shown_width=width_,shown_height=height_;
                if(present_scale_>1){
                    if(@available(macOS 13.0,*)){
                        id<MTLFXSpatialScaler> scaler=present_scaler_;scaler.colorTexture=color_;scaler.outputTexture=present_upscaled_;
                        scaler.inputContentWidth=width_;scaler.inputContentHeight=height_;[scaler encodeToCommandBuffer:commands_];
                        shown=present_upscaled_;shown_width=width_*present_scale_;shown_height=height_*present_scale_;
                    }
                }
                auto encoder=[commands_ blitCommandEncoder];MetalEncoderScope scope{encoder};
                [encoder copyFromTexture:shown sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0)
                          sourceSize:MTLSizeMake(shown_width,shown_height,1) toTexture:immediate_presenter_->texture(index)
                    destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];
                scope.end();auto ready=commands_;const auto timing=trace_frame(ready,request);flush(false);immediate_presenter_->publish(index,ready,timing);return true;
            }
        }
        // 垂直同步的呈現同樣交給呈現執行緒排隊送出：DXGI 的 Present(SyncInterval=1) 是把畫面排進佇列後返回，佇列滿了才等；
        // 繪製執行緒自己等 drawable 時，一幀沒趕上就整個更新週期無法運算（《暗影》1080p 4 核約 7% 的幀掉到 33 ms）。
        // X64ARM_METAL_VSYNC_QUEUE=0 恢復由繪製執行緒直接取 drawable。
        static const bool vsync_queue=[] {const auto* value=std::getenv("X64ARM_METAL_VSYNC_QUEUE");return !value || std::string_view(value)!="0";}();
        const bool interpolating=interpolation_active_.load(std::memory_order_relaxed);
        if(layer_ && (interpolating || (interval_ && vsync_queue))){
            // 畫面內插：把生成畫面與真實畫面（必要時先經 2 倍放大）複製到呈現執行緒的快照後就返回，由它依序各占一個更新週期送出。
            const unsigned shown_width=width_*present_scale_,shown_height=height_*present_scale_;
            if(!interpolation_presenter_ || interpolation_presenter_->width()!=shown_width || interpolation_presenter_->height()!=shown_height){
                interpolation_presenter_.reset();
                interpolation_presenter_=std::make_unique<MetalInterpolationPresenter>(device_,layer_,shown_width,shown_height,color_.pixelFormat);present_queue_active_.store(true,std::memory_order_release);
            }
            if(interpolating && std::exchange(interpolation_drop_,false)){interpolated_=nil;flush(false);return true;}
            auto generated=interpolated_;interpolated_=nil;
            const auto index=interpolation_presenter_->prepare();
            begin_commands();
            const auto stage=[&](id<MTLTexture> source,id<MTLTexture> scaled,id<MTLTexture> target){
                id<MTLTexture> shown=source;
                if(present_scale_>1){
                    if(@available(macOS 13.0,*)){
                        id<MTLFXSpatialScaler> scaler=present_scaler_;scaler.colorTexture=source;scaler.outputTexture=scaled;
                        scaler.inputContentWidth=width_;scaler.inputContentHeight=height_;[scaler encodeToCommandBuffer:commands_];shown=scaled;
                    }
                }
                auto enc=[commands_ blitCommandEncoder];MetalEncoderScope enc_scope{enc};
                [enc copyFromTexture:shown sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(shown_width,shown_height,1)
                           toTexture:target destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];
                enc_scope.end();
            };
            if(generated)stage(generated,present_upscaled_generated_,interpolation_presenter_->generated(index));
            stage(color_,present_upscaled_,interpolation_presenter_->real(index));
            auto ready=commands_;const auto timing=trace_frame(ready,request);flush(false);
            interpolation_presenter_->publish(index,ready,timing,generated!=nil);
            if(generated)++interpolated_frames_;else if(interpolating)++interpolation_missed_;
            return true;
        }
        if(layer_){
            const auto now=CACurrentMediaTime();
            if(present_last_>0){const auto delta=now-present_last_;present_interval_=present_interval_>0?present_interval_*0.8+delta*0.2:delta;}
            present_last_=now;
            begin_commands();
            const auto show=[&](id<MTLTexture> source,id<MTLTexture> scaled,bool real,CFTimeInterval delay)->bool{
                auto drawable=[layer_ nextDrawable];if(!drawable)return false;
                drawables_acquired_.fetch_add(1,std::memory_order_relaxed);
                {auto presented=drawables_presented_;[drawable addPresentedHandler:^(id<MTLDrawable>){presented->fetch_add(1,std::memory_order_release);}];}
                id<MTLTexture> shown=source;unsigned shown_width=width_,shown_height=height_;
                if(present_scale_>1){
                    if(@available(macOS 13.0,*)){
                        id<MTLFXSpatialScaler> scaler=present_scaler_;scaler.colorTexture=source;scaler.outputTexture=scaled;
                        scaler.inputContentWidth=width_;scaler.inputContentHeight=height_;[scaler encodeToCommandBuffer:commands_];
                        shown=scaled;shown_width=width_*present_scale_;shown_height=height_*present_scale_;
                    }
                }
                auto enc=[commands_ blitCommandEncoder];MetalEncoderScope enc_scope{enc};[enc copyFromTexture:shown sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0,0,0) sourceSize:MTLSizeMake(shown_width,shown_height,1) toTexture:drawable.texture destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0,0,0)];enc_scope.end();
                if(real)trace_frame(commands_,request).present(drawable);
                else if(timing_){
                    // 生成畫面不屬於客體提交，另記「generated」事件（frame 為其後真實畫面的序號）；presentedTime 為 0 表示未上屏。
                    auto recorder=timing_;const auto generated_surface=timing_surface_,generated_frame=timing_frame_+1;const auto generated_width=width_,generated_height=height_;
                    [drawable addPresentedHandler:^(id<MTLDrawable> displayed){recorder->frame("generated",generated_surface,generated_frame,generated_width,generated_height,0,0,displayed.presentedTime);}];
                }
                if(delay>0)[commands_ presentDrawable:drawable afterMinimumDuration:delay];else [commands_ presentDrawable:drawable];
                return true;
            };
            if(!show(color_,present_upscaled_,true,0.0))return false;
        }flush(false);return true;}}
    OpenGlRendererInfo info()const override{return {"MacWin",std::string(device_.name.UTF8String)+" (Metal)","1.1 MacWin Metal subset",true};}
    std::string string(unsigned name)override{const auto i=info();switch(name){case 0x1f00:return i.vendor;case 0x1f01:return i.renderer;case 0x1f02:return i.version;case 0x1f03:return gl_extensions();case 0x8b8c:return "4.60 MacWin GLSL compiler";default:error(0x500);return {};}}
    std::string statistics()const override{std::string reasons;for(const auto& [name,count]:gpu_write_reasons_)reasons+=name+":"+std::to_string(count)+",";
        std::string uploads;for(const auto& [key,count]:upload_kinds_)uploads+="b"+std::to_string(key>>1)+((key&1)?"full:":"part:")+std::to_string(count)+",";
        return "opengl_metal_interpolated="+std::to_string(interpolated_frames_.load())+"/"+std::to_string(interpolation_missed_.load())+" opengl_metal_upload_kinds="+uploads+" opengl_metal_gpu_write_reasons="+reasons+" opengl_metal_tess_side="+std::to_string(side_computes_)+" opengl_metal_tess_main="+std::to_string(tess_main_[0])+"/"+std::to_string(tess_main_[1])+"/"+std::to_string(tess_main_[2])+"/"+std::to_string(tess_main_[3])+"/"+std::to_string(tess_main_[4])+" opengl_backend=metal opengl_metal_draws="+std::to_string(draws_)+" opengl_metal_submissions="+std::to_string(submissions_)+" opengl_metal_inflight="+std::to_string(flights_.size())+" opengl_metal_inflight_limit="+std::to_string(flight_limit_)+" opengl_metal_inflight_peak="+std::to_string(flight_peak_)+" opengl_metal_render_encoders="+std::to_string(render_encoders_)+" opengl_metal_encoder_breaks="+[&]{std::string text;for(const auto& [why,count]:encoder_breaks_)text+=why+":"+std::to_string(count)+",";return text.empty()?std::string("none"):text;}()+" opengl_metal_coalesced_draws="+std::to_string(coalesced_draws_)+" metal_compute_encoders="+std::to_string(compute_encoders_)+" metal_coalesced_dispatches="+std::to_string(coalesced_dispatches_)+" metal_binds_skipped="+std::to_string(binds_skipped_)+" metal_binds_set="+std::to_string(binds_set_)+" metal_clears_folded="+std::to_string(clears_folded_)+" metal_clears_encoded="+std::to_string(clears_encoded_)+" metal_draw_timed="+std::to_string(draw_time_count_)+" metal_draw_ns="+[&]{std::string text;for(const auto value:draw_time_ns_)text+=std::to_string(value)+",";return text;}()+" opengl_metal_gpu_busy_ns="+std::to_string(gpu_busy_ns_->load(std::memory_order_relaxed))+" opengl_metal_waits="+std::to_string(wait_count_)+" opengl_metal_wait_ns="+std::to_string(wait_ns_)+" glsl_compiles="+std::to_string(gl_.compiles)+" glsl_links="+std::to_string(gl_.links)+" glsl_compile_ns="+std::to_string(gl_.compile_ns)+" glsl_link_ns="+std::to_string(gl_.link_ns)+" opengl_metal_resource_waits="+std::to_string(resource_wait_count_)+" gl_buffer_uploads="+std::to_string(gl_.buffer_uploads)+" gl_buffer_upload_bytes="+std::to_string(gl_.buffer_upload_bytes)+" gl_direct_vertex_bindings="+std::to_string(gl_.direct_vertex_bindings)+" gl_direct_index_draws="+std::to_string(gl_.direct_index_draws)+" gl_converted_vertices="+std::to_string(gl_.converted_vertices)+cache_statistics()+discard_pool_->statistics()+" metal_discard_in_place="+std::to_string(discard_in_place_)+" metal_discard_staged="+std::to_string(discard_staged_)+" metal_discard_stage_hits="+std::to_string(discard_stage_hits_.load(std::memory_order_relaxed))+" metal_discard_stage_misses="+std::to_string(discard_stage_misses_.load(std::memory_order_relaxed))+" metal_discard_alias="+std::to_string(discard_alias_.load(std::memory_order_relaxed))+" metal_stream_output_gpu_draws="+std::to_string(stream_gpu_draws_)+" metal_stream_output_gpu_bytes="+std::to_string(stream_gpu_bytes_)+" metal_geometry_mesh_draws="+std::to_string(geometry_mesh_draws_)+" metal_indirect_count_masks="+std::to_string(indirect_count_masks_)+" metal_indirect_count_batches="+std::to_string(indirect_count_batches_)+"\n";}
    void array(unsigned index,int size,unsigned type,std::span<const std::uint8_t> bytes,bool enabled)override{if(index>=4 || size<1 || size>4)throw std::invalid_argument("GL array");auto& a=arrays_[index];a.size=size;a.type=type;a.enabled=enabled;a.bytes.assign(bytes.begin(),bytes.end());}
    std::string capture(const std::filesystem::path& path)override{@autoreleasepool{flush(true);std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width_)*height_*4);[color_ getBytes:pixels.data() bytesPerRow:width_*4 fromRegion:MTLRegionMake2D(0,0,width_,height_) mipmapLevel:0];auto bitmap=[[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr pixelsWide:width_ pixelsHigh:height_ bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bitmapFormat:NSBitmapFormatAlphaNonpremultiplied bytesPerRow:width_*4 bitsPerPixel:32];if(!bitmap)throw std::bad_alloc{};for(std::size_t i=0;i<pixels.size();i+=4){std::swap(pixels[i],pixels[i+2]);}std::memcpy(bitmap.bitmapData,pixels.data(),pixels.size());if(!path.parent_path().empty())std::filesystem::create_directories(path.parent_path());if(![[bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:[NSString stringWithUTF8String:path.c_str()] atomically:YES])throw std::runtime_error("Metal PNG capture failed");return "opengl_capture="+path.string()+" backend=metal\n";}}
    bool programmable()const noexcept override{return true;}
    bool copy_state(NativeOpenGlContext& other,std::uint32_t mask)override{
        // wglCopyContext：以來源的 glPushAttrib 快照套用到這個 context，與 glPopAttrib 共用還原規則。
        auto* source=dynamic_cast<MetalGl*>(&other);if(!source)return false;if(source==this)return true;
        restore_attributes(source->capture_attributes(mask));return true;
    }
    OpenGlShareResult share_objects(NativeOpenGlContext& other)override{
        auto* source=dynamic_cast<MetalGl*>(&other);if(!source || source->device_!=device_)return OpenGlShareResult::Unsupported;
        if(textures_.same_group(source->textures_))return OpenGlShareResult::Shared;
        if(!textures_.unused() || !lists_.unused() || !gl_.shaders.unused() || !gl_.programs.unused() || !gl_.buffers.unused() || !gl_.renderbuffers.unused() || compiling_)return OpenGlShareResult::Busy;
        // 共用物件改由同一個 command queue 提交，跨 context 的上傳與取樣維持提交順序。
        flush(true);source->flush(false);queue_=source->queue_;
        textures_.join(source->textures_);lists_.join(source->lists_);gl_.shaders.join(source->gl_.shaders);gl_.programs.join(source->gl_.programs);gl_.buffers.join(source->gl_.buffers);gl_.renderbuffers.join(source->gl_.renderbuffers);
        next_list_.join(source->next_list_);next_texture_.join(source->next_texture_);gl_.next_object.join(source->gl_.next_object);gl_.next_buffer.join(source->gl_.next_buffer);gl_.next_renderbuffer.join(source->gl_.next_renderbuffer);
        return OpenGlShareResult::Shared;
    }
    std::shared_ptr<OpenGlBuffer> buffer_object(std::uint32_t name)override{const auto it=gl_.buffers.find(name);return it==gl_.buffers.end()?nullptr:it->second;}
    std::shared_ptr<OpenGlBuffer> bound_buffer(std::uint32_t target)override{return gl_buffer(target);}
    bool fixed_vertex_supported()const noexcept override{return true;}
    void graphics_fixed_targets(const GraphicsView& color,const GraphicsView& depth)override{if(!color.resource || !metal_resource(color.resource).texture)throw std::invalid_argument("固定管線需要色彩繪製表面");fixed_color_=color;fixed_depth_=depth;fixed_targets_set_=true;}
    bool graphics_fixed_sampler(const std::shared_ptr<GraphicsSampler>& sampler)override{fixed_sampler_=sampler;return true;}
    bool graphics_fixed_texture(const GraphicsView& view)override{if(view.resource && (view.resource->desc.dimension!=3 || view.resource->desc.layers!=1 || view.resource->desc.samples!=1))return false;fixed_texture_=view;return true;}
    void graphics_fixed_stencil(const std::array<std::uint32_t,12>& state)override{fixed_stencil_=state;}
    void graphics_fixed_visibility(const std::shared_ptr<GraphicsResource>& resource,std::uint32_t offset)override{if(resource && (!metal_resource(resource).buffer || offset%8 || std::uint64_t{offset}+8>resource->desc.width))throw std::invalid_argument("固定管線可見度槽無效");fixed_visibility_=resource;fixed_visibility_offset_=offset;}
    void graphics_fixed_draw(const FixedGraphicsDraw& input)override{@autoreleasepool{
        if(input.topology<1 || input.topology>6 || input.viewport_size[0]<=0 || input.viewport_size[1]<=0)throw std::invalid_argument("固定管線圖元／viewport 不合法");
        for(auto index:input.indices)if(index>=input.vertices.size())throw std::invalid_argument("固定管線索引越界");
        auto fixed=input;std::vector<std::uint32_t> fan;
        const auto count=input.indices.empty()?input.vertices.size():input.indices.size();
        if(input.topology==6){if(count<3)return;fan.reserve((count-2)*3);const auto index=[&](std::size_t n){return input.indices.empty()?static_cast<std::uint32_t>(n):input.indices[n];};for(std::size_t n=2;n<count;++n){fan.push_back(index(0));fan.push_back(index(n-1));fan.push_back(index(n));}fixed.indices=fan;}
        const std::array types{MTLPrimitiveTypePoint,MTLPrimitiveTypeLine,MTLPrimitiveTypeLineStrip,MTLPrimitiveTypeTriangle,MTLPrimitiveTypeTriangleStrip,MTLPrimitiveTypeTriangle};
        draw({},types[input.topology-1],false,0,&fixed);
    }}
    std::shared_ptr<GraphicsResource> graphics_resource(const GraphicsResourceDesc&)override;
    std::shared_ptr<GraphicsHeap> graphics_heap(std::uint64_t,bool)override;
    std::shared_ptr<GraphicsResource> graphics_resource_placed(const GraphicsResourceDesc&,const std::shared_ptr<GraphicsHeap>&,std::uint64_t)override;
    bool graphics_tiled_supported()override;
    bool graphics_atomic64_supported()override;
    std::shared_ptr<GraphicsResource> graphics_resource_reserved(const GraphicsResourceDesc&,std::uint64_t)override;
    GraphicsTiling graphics_resource_tiling(const std::shared_ptr<GraphicsResource>&)override;
    void graphics_update_tile_mappings(const std::shared_ptr<GraphicsResource>&,const std::shared_ptr<GraphicsHeap>&,std::vector<GraphicsTileMapping>)override;
    void graphics_tile_alias_copy(const std::shared_ptr<GraphicsResource>&,std::uint32_t,const std::shared_ptr<GraphicsResource>&,std::uint32_t)override;
    // 分塊對映更新：Metal 4 佇列（id<MTL4CommandQueue>，macOS 26 才有，以 id 保存）與排序用事件。
    // sparse_signal_：下一次提交的命令緩衝結尾要送出的值；sparse_wait_：之後的命令緩衝要等的值（sparse_waited_ 為已編碼的最大值）。
    id sparse_queue_;id<MTLSharedEvent> sparse_event_;std::uint64_t sparse_value_{},sparse_signal_{},sparse_wait_{},sparse_waited_{};
    GraphicsResourceAllocation graphics_resource_allocation(const GraphicsResourceDesc&)override;
    std::shared_ptr<GraphicsResource> graphics_buffer_alias(std::shared_ptr<void>,std::span<std::uint8_t>)override;
    void graphics_submission_depth(std::uint32_t depth)override{if(!flight_explicit_)flight_limit_=std::clamp<std::size_t>(depth,1,16);}
    GraphicsView graphics_drawable(bool depth)override{
        auto resource=std::make_shared<MetalResource>();resource->texture=depth?depth_:color_;resource->lease=surface_;
        auto& desc=resource->desc;desc.dimension=3;desc.width=width_;desc.height=height_;desc.format=depth?20:87;desc.bind=depth?0x40:0x28;
        return GraphicsView{resource,desc.format};
    }
    bool graphics_samples_supported(std::uint32_t,std::uint32_t)override;
    bool graphics_vertex_format_supported(std::uint32_t)override;
    std::shared_ptr<GraphicsShader> graphics_shader(std::uint32_t,std::span<const std::uint8_t>)override;
    std::shared_ptr<GraphicsShader> graphics_legacy_shader_variant(std::uint32_t,std::span<const std::uint8_t>,std::uint32_t)override;
    std::shared_ptr<GraphicsShader> graphics_shader_static_samplers(std::uint32_t,std::span<const std::uint8_t>,std::span<const GraphicsStaticSampler>)override;
    std::uint64_t graphics_shader_prefetch(std::uint32_t,std::span<const std::uint8_t>,const std::shared_ptr<SharedWake>&)override;
    bool graphics_shader_ticket_ready(std::uint64_t)override;
    std::shared_ptr<GraphicsShader> graphics_shader_private(std::uint32_t,std::span<const std::uint8_t>)override;
    std::shared_ptr<GraphicsShader> graphics_compute_source(const GraphicsModernShader&)override;
    std::shared_ptr<GraphicsSampler> graphics_sampler(std::span<const std::uint8_t>)override;
    bool graphics_timestamp_supported()const override;
    GraphicsTimestamp graphics_timestamp()override;
    std::optional<std::uint64_t> graphics_gpu_clock()override;
    std::shared_ptr<const GraphicsTimestampFuture> graphics_timestamp_future()override;
    void timestamp_into(const std::shared_ptr<GraphicsTimestampFuture>&);
    void graphics_write(const GraphicsView&,std::span<const std::uint8_t>,std::uint32_t,std::uint32_t)override;
    void graphics_write_discard(const GraphicsView&,std::span<const std::uint8_t>,std::uint32_t,std::uint32_t)override;
    void graphics_write_no_overwrite(const GraphicsView&,std::span<const std::uint8_t>,std::uint32_t,std::uint32_t)override;
    void graphics_write_unused(const GraphicsView&,std::span<const std::uint8_t>)override;
    void graphics_write_region(const GraphicsView&,std::span<const std::uint8_t>,std::uint32_t,std::uint32_t,std::array<std::uint32_t,6>)override;
    std::vector<std::uint8_t> graphics_read(const GraphicsView&)override;
    bool graphics_descriptor(const GraphicsView&,std::uint32_t,std::array<std::uint64_t,2>&,std::shared_ptr<void>&)override;
    bool graphics_sampler_descriptor(const std::shared_ptr<GraphicsSampler>&,std::uint64_t&,std::shared_ptr<void>&)override;
    std::uint32_t graphics_sampler_flags(const std::shared_ptr<GraphicsSampler>& object)override{const auto* sampler=dynamic_cast<const MetalSampler*>(object.get());return sampler?sampler->reduction_flags:0U;}
    void metal_make_resident(MetalResource*,id<MTLResource>);
    id metal_residency_set();
    void metal_make_heap_resident(MetalHeap&,id<MTLHeap>);
    void metal_commit_residency();
    id residency_set_;bool residency_dirty_{};id<MTLTexture> null_texture_;
    std::shared_ptr<GraphicsSampler> null_sampler_; // 取樣器堆積鏡像的空項目
    std::vector<std::uint8_t> graphics_read_completed(const GraphicsView&)override;
    std::vector<std::uint8_t> read_texture(const GraphicsView&,const MetalResource&);
    // DISCARD 整份寫入的預先暫存（見 metal_discard_stage）：discard_stage 可由任何執行緒呼叫，graphics_adopt_discard 只在編碼執行緒。
    id<MTLBuffer> discard_stage(std::size_t length);
    void graphics_adopt_discard(const GraphicsView&,id<MTLBuffer>);
    bool graphics_adopt_alias(const GraphicsView&,const std::shared_ptr<GraphicsResource>&,std::shared_ptr<void>)override;
    void graphics_copy(const GraphicsView&,const GraphicsView&,std::array<std::uint32_t,3>,std::array<std::uint32_t,6>)override;
    bool graphics_copy_buffer_texture(const GraphicsView&,const GraphicsView&,std::uint64_t,std::uint32_t,std::uint32_t,std::array<std::uint32_t,6>,bool)override;
    void graphics_resolve(const GraphicsView&,const GraphicsView&,std::uint32_t)override;
    bool graphics_temporal_upscale_supported()override;
    void graphics_temporal_upscale(const GraphicsTemporalUpscale&)override;
    void graphics_temporal_upscale_release(std::uint64_t)override;
    void graphics_clear(const GraphicsView&,std::array<float,4>,std::uint32_t)override;
    bool graphics_clear_unordered(const GraphicsView&,std::array<std::uint32_t,4>,bool)override;
    void graphics_draw(const GraphicsDraw&)override;
    void graphics_dispatch(const GraphicsStage&,std::array<std::uint32_t,3>)override;
    void graphics_dispatch_indirect(const GraphicsStage&,const std::shared_ptr<GraphicsResource>&,std::uint32_t)override;
    bool graphics_indirect_count_masks(std::span<const GraphicsIndirectCountMask>,const std::shared_ptr<GraphicsResource>&)override;
    bool graphics_resolve_occlusion(std::span<const GraphicsOcclusionQuery>,const std::shared_ptr<GraphicsResource>&,std::uint64_t,bool)override;
    void graphics_handoff(NativeGraphics&,const GraphicsView&)override;
    void graphics_mips(const GraphicsView&)override;
    void graphics_present(const GraphicsView&)override;
    void graphics_capture(const GraphicsDraw&);
    void graphics_trace_dispatch(const GraphicsStage&,std::array<std::uint32_t,3>,const std::shared_ptr<GraphicsResource>&,std::uint32_t);
    void graphics_trace_upload(const char*,const GraphicsView&,std::span<const std::uint8_t>);
    void graphics_trace_copy(const GraphicsView&,const GraphicsView&);
    void graphics_trace_clear(const GraphicsView&,const std::array<std::uint32_t,4>&,bool);
    void graphics_trace_dispatch_pre(const GraphicsStage&);
    void graphics_capture_present(const GraphicsView&);
    void graphics_export_frame(const GraphicsView&,void*,std::size_t,std::uint32_t,std::shared_ptr<void>)override;
    void graphics_flush(bool wait)override{flush(wait);}
    // D3D12 UAV barrier：開著的 render encoder 有像素 UAV 時結束，讓 barrier 之後的 draw 在新 pass 看見寫入（同 pass 內 draw 間不保證順序）。
    // 運算 encoder 預設依序派送，不需處理。
    void graphics_uav_barrier()override{compute_barrier_pending_=true;if(open_render_ && !open_render_uavs_.empty())end_open_render("uav_barrier");}
    void graphics_transition_barrier()override{compute_barrier_pending_=true;}
    // 有待提交工作就提交；回傳最新 flight 的完成旗標（同一 queue 依序完成，涵蓋先前所有提交）。
    // 不為 fence 建立空命令緩衝：那會占用 flight 名額，上限一到 flush 就同步等待，與原本等 GPU 閒置無異。
    // 查詢 End 不再逐次 commit：回傳目前 command buffer 的完成旗標，等 Present／GetData 或 flight 額度才提交。
    // 命令執行緒的中繼 fence：語義同 graphics_fence／graphics_fence_pending，只是旗標由呼叫端先建立。
    void fence_relay(std::shared_ptr<std::atomic<bool>> relay,bool flush_first){
        if(flush_first && commands_)flush(false);else reap();
        if(commands_){
            // 診斷：X64ARM_TRACE_FENCE_RELAY=1 時記錄掛到尚未提交批次的完成旗標（之後要有人 flush 才會觸發）。
            if(static const bool trace=std::getenv("X64ARM_TRACE_FENCE_RELAY")!=nullptr;trace){static std::atomic<unsigned> lines{};
                if(lines.fetch_add(1,std::memory_order_relaxed)<200)std::fprintf(stderr,"[fence_relay] 掛到未提交批次 context=%p flush_first=%d\n",static_cast<void*>(this),flush_first?1:0);}
            if(!commands_relays_)commands_relays_=std::make_shared<MetalFenceRelays>();commands_relays_->attach(std::move(relay));return;}
        if(flights_.empty() || !flights_.back().relays){relay->store(true,std::memory_order_release);return;}
        flights_.back().relays->attach(std::move(relay));
    }
    std::shared_ptr<const std::atomic<bool>> graphics_fence_pending()override{
        reap();
        if(commands_){if(!commands_done_)commands_done_=std::make_shared<std::atomic<bool>>(false);return commands_done_;}
        if(flights_.empty())return std::make_shared<std::atomic<bool>>(true);
        return flights_.back().done;
    }
    std::shared_ptr<const std::atomic<bool>> graphics_fence()override{@autoreleasepool{
        static const bool trace=std::getenv("X64ARM_TRACE_GRAPHICS_STATE")!=nullptr;
        const auto begin=trace?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
        const bool pending=bool(commands_);
        if(commands_)flush(false);else reap();
        if(trace){static std::uint64_t calls=0,pending_calls=0,ns=0;++calls;pending_calls+=pending;ns+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());
            if(calls%500==1)std::fprintf(stderr,"[metal_fence] calls=%llu pending=%llu avg_us=%llu inflight=%zu\n",static_cast<unsigned long long>(calls),static_cast<unsigned long long>(pending_calls),static_cast<unsigned long long>(ns/calls/1000),flights_.size());}
        if(flights_.empty())return std::make_shared<std::atomic<bool>>(true);
        return flights_.back().done;
    }}
    void graphics_bind(id<MTLRenderCommandEncoder>,id<MTLComputeCommandEncoder>,const GraphicsStage&,bool,bool mesh=false,const std::array<unsigned,3>* shift=nullptr);
    // graphics_bind 的 mesh 分支改綁 object 階段（D3D12 amplification shader）。
    bool bind_object_{};
    void metal_commit_sparse_buffer(struct MetalResource&);
    std::shared_ptr<const MetalGeometryMesh> graphics_geometry_mesh(const GraphicsDraw&);
    MetalGeometryDraw graphics_geometry(const GraphicsDraw&,MTLVertexDescriptor*,const std::array<int,32>&,const std::vector<std::array<std::uint32_t,3>>&,const std::string&);
    bool graphics_stream_output(const GraphicsDraw&,const MetalShader&,id<MTLBuffer>,unsigned,unsigned,unsigned);
    std::shared_ptr<GraphicsShader> graphics_translate_shader(std::uint32_t,std::span<const std::uint8_t>,GLSLCrossDependencyData*);
    MetalTessellationDraw graphics_tessellation(const GraphicsDraw&,const std::string&);
    MetalTessellationDraw graphics_modern_tessellation(const GraphicsDraw&);
    std::shared_ptr<MetalTessellationPipeline> graphics_modern_tessellation_pipeline(const GraphicsDraw&);
    MetalTessellationDraw graphics_modern_tessellation_indirect(const GraphicsDraw&,const std::shared_ptr<MetalTessellationPipeline>&);
    bool graphics_modern_tessellation_indirect_ready(const GraphicsDraw&);
    id<MTLComputePipelineState> tessellation_indirect_args_;
    std::shared_ptr<MetalPooledBuffer> graphics_scratch_buffer(std::uint64_t bytes,bool shared);
    std::uint64_t execute(GlOperation op,std::span<const std::uint64_t> a,std::span<const std::uint8_t> data,std::span<std::uint8_t> output)override;
};
#include "metal_gl_vertex_buffers.inc"
#include "metal_gl_program.inc"
#include "metal_gl_texture_environment.inc"
#include "metal_gl_stencil.inc"
#include "metal_geometry.inc"
#include "metal_indirect_count.inc"
#include "metal_loop_compaction.inc"
#include "metal_shader_cache.inc"
#include "metal_programmable.inc"
#include "metal_evaluators.inc"
#include "metal_texgen.inc"
#include "metal_clip.inc"
#include "metal_pixel_transfer.inc"
#include "metal_accumulation.inc"
#include "metal_get_tex_image.inc"
#include "metal_stipple.inc"
#include "metal_select.inc"
#include "metal_timestamp.inc"
#include "metal_graphics_capture.inc"
std::uint64_t MetalGl::execute(GlOperation op,std::span<const std::uint64_t> a,std::span<const std::uint8_t> data,std::span<std::uint8_t> output){@autoreleasepool{
    active_operation_=op;
    const bool current_attribute=op==GlOperation::VertexAttrib1f || op==GlOperation::VertexAttrib2f || op==GlOperation::VertexAttrib3f || op==GlOperation::VertexAttrib4f;
    // 索引、邊旗標與 glCallLists 可出現在 glBegin／glEnd 之間；其他新增操作不可。
    const bool evaluated_vertex=op==GlOperation::EvalCoord1d || op==GlOperation::EvalCoord2d || op==GlOperation::EvalPoint1 || op==GlOperation::EvalPoint2;
    const bool begin_allowed=current_attribute || evaluated_vertex || op==GlOperation::Indexd || op==GlOperation::EdgeFlag || op==GlOperation::CallLists;
    if(begun_ && op>=GlOperation::CreateShader && !begin_allowed){error(0x502);return 0;}
    if(const auto result=programmable_execute(op,a,data,output))return *result;
    const auto u=[&](unsigned i){return static_cast<unsigned>(a[i]);};const auto n=[&](unsigned i){return static_cast<std::int32_t>(u(i));};const auto f=[&](unsigned i){return std::bit_cast<float>(u(i));};const auto d=[&](unsigned i){return std::bit_cast<double>(a[i]);};
    const auto vector=[&](unsigned count,bool wide=false){Vec value{0,0,0,1};for(unsigned i=0;i<count;++i)value[i]=static_cast<float>(number(data,i*(wide?8:4),wide?0x140a:0x1406));return value;};
    if(op==GlOperation::GetError){if(begun_){error(0x502);return 0;}const auto e=error_;error_=0;return e;}
    if(compiling_ && !replaying_ && op!=GlOperation::GetMapdv && op!=GlOperation::GetTexGendv && op!=GlOperation::GetClipPlane && op!=GlOperation::GetTexImage && op!=GlOperation::GetPolygonStipple && op!=GlOperation::GetPixelMap && op!=GlOperation::RenderMode && op!=GlOperation::SelectBuffer && op!=GlOperation::FeedbackBuffer && op!=GlOperation::IsTexture && op!=GlOperation::GetTexLevelParameteriv && op!=GlOperation::GetTexLevelParameterfv && !(op==GlOperation::TexImage2D && (u(0)==0x8064 || u(0)==0x8063)) && op!=GlOperation::EndList && op!=GlOperation::NewList && op!=GlOperation::GenLists && op!=GlOperation::DeleteLists && op!=GlOperation::GenTextures && op!=GlOperation::DeleteTextures && op!=GlOperation::GetIntegerv && op!=GlOperation::GetFloatv && op!=GlOperation::GetDoublev && op!=GlOperation::GetBooleanv && op!=GlOperation::IsEnabled && op!=GlOperation::GetTexEnviv && op!=GlOperation::GetTexEnvfv && op!=GlOperation::GetTexParameteriv && op!=GlOperation::GetTexParameterfv && op!=GlOperation::ReadPixels && op!=GlOperation::PixelStorei && op!=GlOperation::PushClientAttrib && op!=GlOperation::PopClientAttrib && op!=GlOperation::IsList && op!=GlOperation::GetLightfv && op!=GlOperation::GetMaterialfv){
        if(op==GlOperation::TexImage2D || op==GlOperation::TexSubImage2D || op==GlOperation::CopyTexImage2D || op==GlOperation::DrawArrays || op==GlOperation::DrawElements){error(0x502);return 0;}
        const auto bytes=sizeof(Command)+a.size_bytes()+data.size();if(list_bytes_+bytes>32*1024*1024)throw std::bad_alloc{};
        if(op==GlOperation::Bitmap){auto [args,bits]=bitmap_record(a,data);lists_[compiling_].push_back({op,std::move(args),std::move(bits)});}
        else if(op==GlOperation::DrawPixels){auto [args,pixels]=pixels_record(a,data);lists_[compiling_].push_back({op,std::move(args),std::move(pixels)});}else lists_[compiling_].push_back({op,{a.begin(),a.end()},{data.begin(),data.end()}});
        list_bytes_+=bytes;if(compile_mode_==0x1300)return 0;
    }
    const bool attribute=op==GlOperation::Materialf || op==GlOperation::Materialfv || op==GlOperation::Color3f || op==GlOperation::Color4f || op==GlOperation::Color4fv || op==GlOperation::Color4dv || op==GlOperation::TexCoord2f || op==GlOperation::TexCoord2fv || op==GlOperation::TexCoord4fv || op==GlOperation::TexCoord4dv || op==GlOperation::Normal3f || op==GlOperation::Normal3fv || op==GlOperation::Normal3dv;
    const bool position=evaluated_vertex || op==GlOperation::Vertex2f || op==GlOperation::Vertex2i || op==GlOperation::Vertex3f || op==GlOperation::Vertex3fv || op==GlOperation::Vertex4fv || op==GlOperation::Vertex4dv;
    if(begun_ && !attribute && !position && op!=GlOperation::End && op!=GlOperation::CallList && op!=GlOperation::CallLists && op!=GlOperation::Indexd && op!=GlOperation::EdgeFlag){error(0x502);return 0;}
    try {switch(op){
    case GlOperation::Map1d:case GlOperation::Map2d:case GlOperation::MapGrid1d:case GlOperation::MapGrid2d:case GlOperation::EvalCoord1d:case GlOperation::EvalCoord2d:
    case GlOperation::EvalMesh1:case GlOperation::EvalMesh2:case GlOperation::EvalPoint1:case GlOperation::EvalPoint2:case GlOperation::GetMapdv:return evaluator(op,a,data,output);
    case GlOperation::TexGendv:case GlOperation::GetTexGendv:return texgen(op,a,data,output);
    case GlOperation::ClipPlane:case GlOperation::GetClipPlane:return clip_plane(op,a,data,output);
    case GlOperation::GetTexImage:return get_tex_image(a,output);
    case GlOperation::LineStipple:case GlOperation::PolygonStipple:case GlOperation::GetPolygonStipple:return stipple(op,a,data,output);
    case GlOperation::PixelTransfer:case GlOperation::PixelMap:case GlOperation::GetPixelMap:return pixel_transfer(op,a,data,output);
    case GlOperation::DrawPixels:draw_pixels(a,data);break;
    case GlOperation::Accum:case GlOperation::ClearAccum:case GlOperation::LogicOp:return accumulation(op,a);
    case GlOperation::CopyPixels:copy_pixels(a);break;
    case GlOperation::Begin:if(u(0)>9)error(0x500);else {begun_=true;primitive_=u(0);vertices_.clear();}break;
    case GlOperation::End:if(!begun_)error(0x502);else {begun_=false;end_primitive();}break;
    case GlOperation::Vertex2f:vertex({f(0),f(1),0,1});break;case GlOperation::Vertex2i:vertex({static_cast<float>(n(0)),static_cast<float>(n(1)),0,1});break;
    case GlOperation::Vertex3f:vertex({f(0),f(1),f(2),1});break;case GlOperation::Vertex3fv:vertex(vector(3));break;case GlOperation::Vertex4fv:vertex(vector(4));break;case GlOperation::Vertex4dv:vertex(vector(4,true));break;
    case GlOperation::Color3f:state_.color={f(0),f(1),f(2),1};break;case GlOperation::Color4f:state_.color={f(0),f(1),f(2),f(3)};break;case GlOperation::Color4fv:state_.color=vector(4);break;case GlOperation::Color4dv:state_.color=vector(4,true);break;
    case GlOperation::TexCoord2f:state_.texcoord={f(0),f(1),0,1};break;case GlOperation::TexCoord2fv:state_.texcoord=vector(2);break;case GlOperation::TexCoord4fv:state_.texcoord=vector(4);break;case GlOperation::TexCoord4dv:state_.texcoord=vector(4,true);break;
    case GlOperation::Normal3f:state_.normal={f(0),f(1),f(2),0};break;case GlOperation::Normal3fv:state_.normal=vector(3);break;case GlOperation::Normal3dv:state_.normal=vector(3,true);break;
    case GlOperation::ClearColor:for(unsigned i=0;i<4;++i)state_.clear[i]=std::clamp(f(i),0.0F,1.0F);break;
    case GlOperation::DepthRange:state_.depth_range={std::clamp(d(0),0.,1.),std::clamp(d(1),0.,1.)};break;
    case GlOperation::ClearDepth:state_.depth_clear=std::clamp(d(0),0.,1.);break;
    case GlOperation::Clear:{if(u(0)&~0x4700U){error(0x501);break;}if(!u(0) || state_.render_mode!=0x1c00)break;
        // GL_ACCUM_BUFFER_BIT 只受剪裁測試影響，以累積緩衝運算清除；其餘位元走一般清除。
        if(u(0)&0x200)accum_compute(0,0,state_.accum_clear);if(!(u(0)&0x4500U))break;const auto z=static_cast<float>(state_.depth_clear*2-1);const std::array<Vertex,3> v{{{{-1,-1,z,1},state_.clear,{0,0,0,1}},{{3,-1,z,1},state_.clear,{0,0,0,1}},{{-1,3,z,1},state_.clear,{0,0,0,1}}}};draw(v,MTLPrimitiveTypeTriangle,true,u(0)&0x4500U);break;}
    case GlOperation::CullFace:if(u(0)!=0x404 && u(0)!=0x405 && u(0)!=0x408)error(0x500);else state_.cull_face=u(0);break;
    case GlOperation::FrontFace:if(u(0)!=0x900 && u(0)!=0x901)error(0x500);else state_.front_face=u(0);break;
    case GlOperation::Enable:case GlOperation::Disable:{const auto cap=u(0);if(!toggle_cap(cap)){error(0x500);break;}if(op==GlOperation::Enable){state_.enabled.insert(cap);if(cap==0xb57)track_color();}else state_.enabled.erase(cap);if(cap>=0xc60 && cap<=0xc63)state_.texgen_mask=texgen_mask();break;}
    case GlOperation::IsEnabled:if(!toggle_cap(u(0))){error(0x500);return 0;}return state_.enabled.contains(u(0));
    case GlOperation::BlendFunc:if(!factor(u(0)) || !factor(u(1)) || u(1)==0x308)error(0x500);else {state_.blend_src=u(0);state_.blend_dst=u(1);}break;
    case GlOperation::StencilFunc:if(u(0)<0x200 || u(0)>0x207)error(0x500);else {state_.stencil.function=u(0);state_.stencil.reference=static_cast<unsigned>(std::clamp(n(1),0,255));state_.stencil.read_mask=u(2);}break;
    case GlOperation::StencilMask:state_.stencil.write_mask=u(0);break;
    case GlOperation::StencilOp:if(!gl_stencil_operation(u(0)) || !gl_stencil_operation(u(1)) || !gl_stencil_operation(u(2)))error(0x500);else {state_.stencil.fail=u(0);state_.stencil.depth_fail=u(1);state_.stencil.pass=u(2);}break;
    case GlOperation::ClearStencil:state_.stencil.clear=u(0)&255U;break;
    case GlOperation::AlphaFunc:if(u(0)<0x200 || u(0)>0x207)error(0x500);else {state_.alpha_func=u(0);state_.alpha_ref=std::clamp(f(1),0.F,1.F);}break;
    case GlOperation::DepthFunc:if(u(0)<0x200 || u(0)>0x207)error(0x500);else state_.depth_func=u(0);break;
    case GlOperation::DepthMask:state_.depth_write=u(0)!=0;break;
    case GlOperation::ColorMask:state_.color_mask=(u(0)?1U:0U)|(u(1)?2U:0U)|(u(2)?4U:0U)|(u(3)?8U:0U);break;
    case GlOperation::LineWidth:if(!(f(0)>0))error(0x501);else state_.line_width=f(0);break;
    case GlOperation::PointSize:if(!(f(0)>0))error(0x501);else state_.point_size=f(0);break;
    case GlOperation::IndexMask:state_.index_mask=u(0);break;
    case GlOperation::PixelZoom:state_.pixel_zoom={f(0),f(1)};break;
    case GlOperation::RenderMode:case GlOperation::SelectBuffer:case GlOperation::FeedbackBuffer:case GlOperation::InitNames:case GlOperation::LoadName:
    case GlOperation::PushName:case GlOperation::PopName:case GlOperation::PassThrough:return select_feedback(op,a,output);
    case GlOperation::ShadeModel:if(u(0)!=0x1d01)error(u(0)==0x1d00?0x502:0x500);break;
    case GlOperation::Hint:if(u(1)<0x1100 || u(1)>0x1102)error(0x500);else if(u(0)==0xc54)state_.fog_hint=u(1);else if(u(0)==0xc50)state_.perspective_hint=u(1);else error(0x500);break;
    case GlOperation::Lightfv:{
        if(u(0)<0x4000 || u(0)>0x4007){error(0x500);break;}auto& light=state_.lights[u(0)-0x4000];
        switch(u(1)){
        case 0x1200:light.ambient=vector(4);break;case 0x1201:light.diffuse=vector(4);break;case 0x1202:light.specular=vector(4);break;
        case 0x1203:light.position=transform(matrices_[0].back(),vector(4));break;
        case 0x1204:{auto direction=vector(3);direction[3]=0;light.direction=transform(matrices_[0].back(),direction);break;}
        case 0x1205:{const auto value=vector(1)[0];if(value<0 || value>128)error(0x501);else light.spot[0]=value;break;}
        case 0x1206:{const auto value=vector(1)[0];if(value!=180 && (value<0 || value>90))error(0x501);else {light.spot[2]=value;light.spot[1]=value==180?-1:std::cos(value*0.017453292519943295F);}break;}
        case 0x1207:case 0x1208:case 0x1209:{const auto value=vector(1)[0];if(value<0)error(0x501);else light.attenuation[u(1)-0x1207]=value;break;}
        default:error(0x500);break;}break;
    }
    case GlOperation::Materialf:case GlOperation::Materialfv:{
        if(u(0)!=0x404 && u(0)!=0x405 && u(0)!=0x408){error(0x500);break;}
        if(op==GlOperation::Materialf && u(1)!=0x1601){error(0x500);break;}
        const unsigned name=u(1);if(name!=0x1200 && name!=0x1201 && name!=0x1202 && name!=0x1600 && name!=0x1601 && name!=0x1602 && name!=0x1603){error(0x500);break;}
        const auto value=op==GlOperation::Materialf?Vec{f(2),0,0,0}:vector(name==0x1601?1:name==0x1603?3:4);
        if(name==0x1601 && (value[0]<0 || value[0]>128)){error(0x501);break;}
        for(unsigned face=0;face<2;++face){if(u(0)!=0x408 && u(0)!=0x404+face)continue;auto& material=state_.materials[face];
            const auto set=[&](unsigned parameter,Vec& target){if(!color_tracked(face,parameter))target=value;};
            switch(name){case 0x1200:set(0x1200,material.ambient);break;case 0x1201:set(0x1201,material.diffuse);break;case 0x1202:set(0x1202,material.specular);break;
            case 0x1600:set(0x1600,material.emission);break;case 0x1601:material.shininess=value;break;case 0x1602:set(0x1200,material.ambient);set(0x1201,material.diffuse);break;case 0x1603:material.indexes=value;break;}
        }break;
    }
    case GlOperation::Fogf:case GlOperation::Fogi:case GlOperation::Fogfv:{
        if(u(0)==0xb66){if(op!=GlOperation::Fogfv){error(0x500);break;}auto color=vector(4);for(auto& c:color)c=std::clamp(c,0.F,1.F);state_.fog.color=color;break;}
        const float value=op==GlOperation::Fogfv?vector(1)[0]:op==GlOperation::Fogi?static_cast<float>(n(1)):f(1);
        switch(u(0)){
        case 0xb61:state_.fog.index=value;break;
        case 0xb62:if(value<0)error(0x501);else state_.fog.density=value;break;
        case 0xb63:state_.fog.start=value;break;case 0xb64:state_.fog.end=value;break;
        case 0xb65:if(value!=0x800 && value!=0x801 && value!=0x2601)error(0x500);else state_.fog.mode=static_cast<unsigned>(value);break;
        default:error(0x500);break;}break;
    }
    case GlOperation::Viewport:case GlOperation::Scissor:if(n(2)<0 || n(3)<0)error(0x501);else {auto& rect=op==GlOperation::Viewport?state_.viewport:state_.scissor;rect={n(0),n(1),op==GlOperation::Viewport?std::min(n(2),16384):n(2),op==GlOperation::Viewport?std::min(n(3),16384):n(3)};}break;
    case GlOperation::MatrixMode:if(u(0)<0x1700 || u(0)>0x1702)error(0x500);else state_.matrix_mode=u(0);break;
    case GlOperation::LoadIdentity:matrix()=identity();break;
    case GlOperation::LoadMatrixf:case GlOperation::MultMatrixf:{if(data.size()!=64)throw std::invalid_argument("matrix bounds");Matrix m;std::memcpy(m.data(),data.data(),64);matrix()=op==GlOperation::LoadMatrixf?m:multiply(matrix(),m);break;}
    case GlOperation::PushMatrix:{auto& stack=matrices_[state_.matrix_mode-0x1700];if(stack.size()>=(state_.matrix_mode==0x1700?32U:2U))error(0x503);else stack.push_back(stack.back());break;}
    case GlOperation::PopMatrix:{auto& stack=matrices_[state_.matrix_mode-0x1700];if(stack.size()==1)error(0x504);else stack.pop_back();break;}
    case GlOperation::Translatef:{auto m=identity();m[12]=f(0);m[13]=f(1);m[14]=f(2);matrix()=multiply(matrix(),m);break;}
    case GlOperation::Scalef:{auto m=identity();m[0]=f(0);m[5]=f(1);m[10]=f(2);matrix()=multiply(matrix(),m);break;}
    case GlOperation::Rotatef:{const auto length=std::sqrt(f(1)*f(1)+f(2)*f(2)+f(3)*f(3));if(length==0)break;const float x=f(1)/length,y=f(2)/length,z=f(3)/length,t=f(0)*0.017453292519943295F,c=std::cos(t),s=std::sin(t),q=1-c;Matrix m{x*x*q+c,y*x*q+z*s,x*z*q-y*s,0,x*y*q-z*s,y*y*q+c,y*z*q+x*s,0,x*z*q+y*s,y*z*q-x*s,z*z*q+c,0,0,0,0,1};matrix()=multiply(matrix(),m);break;}
    case GlOperation::Ortho:case GlOperation::Frustum:case GlOperation::Perspective:{double l,r,b,t,near,far;if(op==GlOperation::Perspective){near=d(2);far=d(3);t=near*std::tan(d(0)*3.141592653589793/360);b=-t;r=t*d(1);l=-r;}else {l=d(0);r=d(1);b=d(2);t=d(3);near=d(4);far=d(5);}if(l==r || b==t || near==far || (op!=GlOperation::Ortho && (near<=0 || far<=0))){error(0x501);break;}Matrix m{};if(op==GlOperation::Ortho){m[0]=static_cast<float>(2/(r-l));m[5]=static_cast<float>(2/(t-b));m[10]=static_cast<float>(-2/(far-near));m[12]=static_cast<float>(-(r+l)/(r-l));m[13]=static_cast<float>(-(t+b)/(t-b));m[14]=static_cast<float>(-(far+near)/(far-near));m[15]=1;}else {m[0]=static_cast<float>(2*near/(r-l));m[5]=static_cast<float>(2*near/(t-b));m[8]=static_cast<float>((r+l)/(r-l));m[9]=static_cast<float>((t+b)/(t-b));m[10]=static_cast<float>(-(far+near)/(far-near));m[11]=-1;m[14]=static_cast<float>(-2*far*near/(far-near));}matrix()=multiply(matrix(),m);break;}
    case GlOperation::BindTexture:if((u(0)!=0xde1 && u(0)!=0xde0) || u(1)==UINT32_MAX || u(1)==texture_1d_default)error(0x500);else {
        if(!textures_.contains(u(1)) && textures_.size()>=4096)throw std::bad_alloc{};auto& texture=textures_[u(1)];
        if(u(1) && texture.target && texture.target!=u(0)){error(0x502);break;}texture.created=true;if(u(1))texture.target=u(0);if(u(0)==0xde1)state_.binding=u(1);else state_.binding_1d=u(1);}break;
    case GlOperation::TexEnvi:case GlOperation::TexEnvf:case GlOperation::TexEnviv:case GlOperation::TexEnvfv:case GlOperation::GetTexEnviv:case GlOperation::GetTexEnvfv:texture_environment(op,a,data,output);break;
    case GlOperation::TextureCombine:if(u(0)<2 || u(0)>4 || u(1)<2 || u(1)>4)error(0x500);else{state_.texture_color_op=u(0);state_.texture_alpha_op=u(1);state_.texture_arguments=a.size()>2?u(2):(0x80000000U|2U|(1U<<6)|(2U<<12)|(1U<<18));state_.texture_combine_enabled=a.size()>3 && u(3);state_.environments[gl_.active_texture].mode=0;}break;
    case GlOperation::IsTexture:{const auto found=textures_.find(u(0));return u(0)!=0 && u(0)!=UINT32_MAX && found!=textures_.end() && found->second.created;}
    case GlOperation::GenTextures:if(n(0)<0 || static_cast<std::size_t>(u(0))*4>output.size())error(0x501);else if(u(0)>4096-textures_.size())throw std::bad_alloc{};else for(unsigned i=0;i<u(0);++i){while(textures_.contains(next_texture_) && next_texture_!=UINT32_MAX)++next_texture_;if(next_texture_==UINT32_MAX)throw std::bad_alloc{};const auto name=next_texture_++;textures_.try_emplace(name);std::memcpy(output.data()+i*4,&name,4);}break;
    case GlOperation::DeleteTextures:if(n(0)<0 || static_cast<std::size_t>(u(0))*4>data.size())error(0x501);else {static const bool delete_sync=[] {const auto* value=std::getenv("X64ARM_METAL_DELETE_SYNC");return value && std::string_view(value)=="1";}();if(delete_sync)flush(true);for(unsigned i=0;i<u(0);++i){unsigned id;std::memcpy(&id,data.data()+i*4,4);if(id && id!=UINT32_MAX){if(const auto found=textures_.find(id);found!=textures_.end()){if(!delete_sync && (found->second.native || found->second.lease))retired_textures_.push_back(std::move(found->second));textures_.erase(found);}for(auto& unit:gl_.texture_units)if(unit==id)unit=0;if(state_.binding==id)state_.binding=0;if(state_.binding_1d==id)state_.binding_1d=0;}}if(retired_textures_.size()>=1024)flush(false,"delete_textures");}break;
    case GlOperation::PolygonOffset:state_.polygon_offset={f(0),f(1)};break;
    case GlOperation::GetTexParameteriv:case GlOperation::GetTexParameterfv:{
        const auto* bound=bound_texture(u(0));if(!bound){error(0x500);break;}const auto& t=*bound;std::array<float,4> values{};unsigned count=1;
        switch(u(1)){
        case 0x2800:values[0]=static_cast<float>(t.mag);break;case 0x2801:values[0]=static_cast<float>(t.min);break;
        case 0x2802:values[0]=static_cast<float>(t.s);break;case 0x2803:values[0]=static_cast<float>(t.t);break;
        case 0x813d:values[0]=static_cast<float>(t.max_level);break;case 0x84fe:values[0]=static_cast<float>(t.anisotropy);break;
        case 0x1004:count=4;values=t.border;break;case 0x8066:values[0]=t.priority;break;case 0x8067:values[0]=1;break;
        case 0x8072:values[0]=0x2901;break;case 0x813a:values[0]=t.min_lod;break;case 0x813b:values[0]=t.max_lod;break;case 0x8501:values[0]=t.lod_bias;break;
        case 0x813c:values[0]=static_cast<float>(t.base_level);break;case 0x884c:values[0]=static_cast<float>(t.compare_mode);break;case 0x8191:values[0]=t.generate_mipmap?1.F:0.F;break;
        case 0x884b:values[0]=static_cast<float>(t.depth_mode);break;case 0x884d:values[0]=static_cast<float>(t.compare_func);break;
        default:error(0x500);break;}
        if(output.size()<count*4)throw std::invalid_argument("texture query bounds");
        for(unsigned i=0;i<count;++i){if(op==GlOperation::GetTexParameterfv)std::memcpy(output.data()+i*4,&values[i],4);else{const bool color=u(1)==0x1004 || u(1)==0x8066;const auto value=color?static_cast<std::int32_t>(std::clamp(std::round(static_cast<double>(values[i])*2147483647.0),-2147483648.0,2147483647.0)):static_cast<std::int32_t>(values[i]);std::memcpy(output.data()+i*4,&value,4);}}break;
    }
    case GlOperation::CopyTexSubImage2D:{
        auto* bound=bound_texture(u(0));if(!bound){error(0x500);break;}if(n(1)<0 || u(1)>14 || n(2)<0 || n(3)<0 || n(6)<0 || n(7)<0 || (u(0)==0xde0 && (u(3) || u(7)!=1))){error(0x501);break;}
        auto& texture=*bound;if(!texture.native || !texture.formats.contains(u(1))){error(0x502);break;}
        const auto width=std::max<NSUInteger>(1,texture.native.width>>u(1)),height=std::max<NSUInteger>(1,texture.native.height>>u(1));
        if(u(2)>width || u(3)>height || u(6)>width-u(2) || u(7)>height-u(3)){error(0x501);break;}
        if(!u(6) || !u(7))break;
        // 先保存來源像素，再更新目的紋理；重疊、FBO 與預設 framebuffer 共用讀回及格式轉換。
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(u(6))*u(7)*4);
        auto saved=pixel_;struct Restore {decltype(pixel_)& target;decltype(pixel_) saved;~Restore(){target=std::move(saved);}} restore{pixel_,std::move(saved)};
        pixel_.clear();pixel_[0xd05]=pixel_[0xcf5]=1;
        const std::array<std::uint64_t,6> read{a[4],a[5],a[6],a[7],0x1908,0x1401};
        // 像素傳輸只在寫入紋理時套用一次，內部讀回暫停。
        struct Transfer {PixelTransferState& target;PixelTransferState saved;~Transfer(){target=saved;}} transfer{state_.transfer,std::exchange(state_.transfer,PixelTransferState{})};
        const auto old_error=error_;error_=0;execute(GlOperation::ReadPixels,read,{},pixels);const auto read_error=error_;error_=old_error?old_error:read_error;if(read_error)break;
        const std::array<std::uint64_t,8> write{a[0],a[1],a[2],a[3],a[6],a[7],0x1908,0x1401};gl_texture(write,pixels,true);break;
    }
    case GlOperation::TexParameteri:case GlOperation::TexParameterf:{if(u(1)==0x8066){const auto value=op==GlOperation::TexParameterf?f(2):static_cast<float>(std::max(-1.0,n(2)/2147483647.0));if(!bound_texture(u(0)))error(0x500);else bound_texture(u(0))->priority=std::clamp(value,0.F,1.F);break;}if(u(1)==0x84fe){const auto value=op==GlOperation::TexParameterf?f(2):static_cast<float>(n(2));if(!bound_texture(u(0)))error(0x500);else if(!std::isfinite(value) || value<1)error(0x501);else bound_texture(u(0))->anisotropy=static_cast<unsigned>(std::clamp(value,1.F,16.F));break;}
        if(u(1)==0x8501 || u(1)==0x813a || u(1)==0x813b){const auto value=op==GlOperation::TexParameterf?f(2):static_cast<float>(n(2));auto* bound=bound_texture(u(0));if(!bound){error(0x500);break;}if(!std::isfinite(value)){error(0x501);break;}(u(1)==0x8501?bound->lod_bias:u(1)==0x813a?bound->min_lod:bound->max_lod)=value;break;}
        if(op==GlOperation::TexParameterf && (!std::isfinite(f(2)) || f(2)<0 || f(2)>65535)){error(0x500);break;}const auto value=op==GlOperation::TexParameteri?u(2):static_cast<unsigned>(f(2));auto* bound=bound_texture(u(0));if(!bound){error(0x500);break;}auto& t=*bound;if(u(1)==0x813d){if(value>INT32_MAX)error(0x501);else t.max_level=value;}else if(u(1)==0x813c){if(value>INT32_MAX)error(0x501);else t.base_level=value;}
        else if(u(1)==0x884c){if(value!=0 && value!=0x884e)error(0x500);else t.compare_mode=value;}else if(u(1)==0x884d){if(value<0x200 || value>0x207)error(0x500);else t.compare_func=value;}
        else if(u(1)==0x884b){if(value!=0x1909 && value!=0x8049 && value!=0x1906 && value!=0x1903)error(0x500);else t.depth_mode=value;}else if(u(1)==0x8191){t.generate_mipmap=value!=0;}else if(u(1)==0x2801){if(value!=0x2600 && value!=0x2601 && (value<0x2700 || value>0x2703))error(0x500);else t.min=value;}else if(u(1)==0x2800){if(value!=0x2600 && value!=0x2601)error(0x500);else t.mag=value;}else if(u(1)==0x2802 || u(1)==0x2803){if(value!=0x2900 && value!=0x2901 && value!=0x812f && value!=0x812d && value!=0x8370)error(0x500);else (u(1)==0x2802?t.s:t.t)=value;}else error(0x500);break;}
    case GlOperation::GetTexLevelParameteriv:case GlOperation::GetTexLevelParameterfv:texture_level(op,a,output);break;
    case GlOperation::TexImage2D:case GlOperation::TexSubImage2D:gl_texture(a,data,op==GlOperation::TexSubImage2D);break;
    case GlOperation::PixelStorei:if((u(0)<0xcf0 || u(0)>0xcf5) && (u(0)<0xd00 || u(0)>0xd05))error(0x500);else if(n(1)<0 || ((u(0)&15)==5 && u(1)!=1 && u(1)!=2 && u(1)!=4 && u(1)!=8))error(0x501);else pixel_[u(0)]=(u(0)&15)<=1?(u(1)?1:0):n(1);break;
    case GlOperation::PushClientAttrib:if(pixel_stack_.size()>=16)error(0x503);else pixel_stack_.push_back((u(0)&1)?pixel_:std::map<unsigned,int>{});break;
    case GlOperation::PopClientAttrib:if(pixel_stack_.empty())error(0x504);else {if(!pixel_stack_.back().empty())pixel_=pixel_stack_.back();pixel_stack_.pop_back();}break;
    case GlOperation::PushAttrib:if(u(0)!=0xfffffU && (u(0)&~0xfffffU))error(0x501);else if(attributes_.size()>=16)error(0x503);else attributes_.push_back(capture_attributes(u(0)));break;
    case GlOperation::PopAttrib:if(attributes_.empty())error(0x504);else {const auto snapshot=std::move(attributes_.back());attributes_.pop_back();restore_attributes(snapshot);}break;
    case GlOperation::NewList:if(compiling_ || !u(0) || (u(1)!=0x1300 && u(1)!=0x1301))error(0x502);else {if(!lists_.contains(u(0)) && lists_.size()>=65536)throw std::bad_alloc{};for(const auto& c:lists_[u(0)])list_bytes_-=sizeof(Command)+c.args.size()*8+c.data.size();lists_[u(0)].clear();compiling_=u(0);compile_mode_=u(1);}break;
    case GlOperation::EndList:if(!compiling_)error(0x502);else compiling_=0;break;
    case GlOperation::GenLists:if(n(0)<0)error(0x501);else if(u(0)){
        if(u(0)>65536 || lists_.size()+u(0)>65536)throw std::bad_alloc{};
        std::uint64_t candidate=next_list_;for(auto it=lists_.lower_bound(next_list_);it!=lists_.end() && it->first<candidate+u(0);++it)candidate=std::uint64_t{it->first}+1;
        if(candidate+u(0)>UINT32_MAX)throw std::bad_alloc{};const auto first=static_cast<unsigned>(candidate);next_list_=first;for(unsigned i=0;i<u(0);++i)lists_.try_emplace(next_list_++);return first;}break;
    case GlOperation::DeleteLists:if(n(1)<0)error(0x501);else for(auto it=lists_.lower_bound(u(0));it!=lists_.end() && std::uint64_t{it->first}<std::uint64_t{u(0)}+u(1);){for(const auto& c:it->second)list_bytes_-=sizeof(Command)+c.args.size()*8+c.data.size();it=lists_.erase(it);}break;
    case GlOperation::CallList:if(recursion_>=64)error(0x503);else if(const auto it=lists_.find(u(0));it!=lists_.end()){const bool saved=replaying_;replaying_=true;++recursion_;try{for(const auto& c:it->second)execute(c.op,c.args,c.data,{});}catch(...){--recursion_;replaying_=saved;throw;}--recursion_;replaying_=saved;}break;
    case GlOperation::DrawArrays:case GlOperation::DrawElements:{if(!arrays_[0].enabled)break;const unsigned count=u(op==GlOperation::DrawArrays?2:1);if(count>1048576 || u(0)>9){error(0x501);break;}primitive_=u(0);vertices_.clear();begun_=true;try{for(unsigned i=0;i<count;++i)array_vertex(op==GlOperation::DrawArrays?u(1)+i:static_cast<unsigned>(number(data,static_cast<std::size_t>(i)*unit(u(2)),u(2))));}catch(...){begun_=false;vertices_.clear();throw;}begun_=false;end_primitive();break;}
    case GlOperation::GetIntegerv:case GlOperation::GetFloatv:case GlOperation::GetDoublev:case GlOperation::GetBooleanv:query(op,u(0),output);break;
    case GlOperation::ReadPixels:read_pixels(a,output);break;
    case GlOperation::DrawBuffer:case GlOperation::ReadBuffer:if(u(0)!=0x404 && u(0)!=0x405)error(0x500);else (op==GlOperation::DrawBuffer?state_.draw_buffer:state_.read_buffer)=u(0);break;
    case GlOperation::Flush:flush(false);break;case GlOperation::Finish:flush(true);break;
    case GlOperation::RasterPos4dv:raster_position(vector(4,true));break;
    case GlOperation::Bitmap:gl_bitmap(a,data);break;
    case GlOperation::Indexd:state_.current_index=d(0);break;
    case GlOperation::EdgeFlag:state_.edge_flag=u(0)!=0;break;
    case GlOperation::ClearIndex:state_.clear_index=f(0);break;
    case GlOperation::IsList:return u(0)!=0 && lists_.contains(u(0));
    case GlOperation::ListBase:state_.list_base=u(0);break;
    case GlOperation::CallLists:{
        // 名稱在執行時才加上目前清單基底；展開出的 glCallList 不另行編入清單。
        const bool saved=replaying_;replaying_=true;
        try{for(std::size_t at=0;at+4<=data.size();at+=4){std::uint32_t offset=0;std::memcpy(&offset,data.data()+at,4);const std::array<std::uint64_t,1> list{std::uint64_t{state_.list_base+offset}};execute(GlOperation::CallList,list,{},{});}}
        catch(...){replaying_=saved;throw;}replaying_=saved;break;}
    case GlOperation::LightModelfv:{
        const auto name=u(0);if(name!=0xb51 && name!=0xb52 && name!=0xb53 && name!=0x81f8){error(0x500);break;}const auto value=vector(name==0xb53?4:1);
        if(name==0xb53)state_.light_model_ambient=value;else if(name==0xb51)state_.light_model_local=value[0]!=0;else if(name==0xb52)state_.light_model_two_side=value[0]!=0;
        else if(value[0]!=0x81f9 && value[0]!=0x81fa)error(0x500);else state_.light_model_color_control=static_cast<unsigned>(value[0]);break;}
    case GlOperation::GetLightfv:case GlOperation::GetMaterialfv:{
        Vec value{};unsigned count=4;
        if(op==GlOperation::GetLightfv){if(u(0)<0x4000 || u(0)>0x4007){error(0x500);break;}const auto& light=state_.lights[u(0)-0x4000];
            switch(u(1)){case 0x1200:value=light.ambient;break;case 0x1201:value=light.diffuse;break;case 0x1202:value=light.specular;break;case 0x1203:value=light.position;break;
            case 0x1204:value=light.direction;count=3;break;case 0x1205:value[0]=light.spot[0];count=1;break;case 0x1206:value[0]=light.spot[2];count=1;break;
            case 0x1207:case 0x1208:case 0x1209:value[0]=light.attenuation[u(1)-0x1207];count=1;break;default:count=0;break;}}
        else {if(u(0)!=0x404 && u(0)!=0x405){error(0x500);break;}const auto& material=state_.materials[u(0)-0x404];
            switch(u(1)){case 0x1200:value=material.ambient;break;case 0x1201:value=material.diffuse;break;case 0x1202:value=material.specular;break;case 0x1600:value=material.emission;break;
            case 0x1601:value=material.shininess;count=1;break;case 0x1603:value=material.indexes;count=3;break;default:count=0;break;}}
        if(!count){error(0x500);break;}if(output.size()<count*4U)throw std::invalid_argument("light query bounds");std::memcpy(output.data(),value.data(),count*4U);break;}
    case GlOperation::ColorMaterial:
        if((u(0)!=0x404 && u(0)!=0x405 && u(0)!=0x408) || (u(1)!=0x1200 && u(1)!=0x1201 && u(1)!=0x1202 && u(1)!=0x1600 && u(1)!=0x1602))error(0x500);
        else {state_.color_material_face=u(0);state_.color_material_mode=u(1);track_color();}break;
    case GlOperation::CopyTexImage2D:{
        // 先以 TexImage2D 共用驗證與配置，成功後與 CopyTexSubImage2D 共用讀回及格式轉換。
        const std::array<std::uint64_t,8> image{a[0],a[1],a[2],a[5],a[6],a[7],0x1908,0x1401};
        const auto old_error=error_;error_=0;gl_texture(image,{},false);const auto image_error=error_;error_=old_error?old_error:image_error;if(image_error)break;
        const std::array<std::uint64_t,8> copy{a[0],a[1],0,0,a[3],a[4],a[5],a[6]};execute(GlOperation::CopyTexSubImage2D,copy,{},{});break;}
    case GlOperation::PrioritizeTextures:
        // 名稱 0 或尚未建立的貼圖依規格略過；優先權限制在 [0,1]。
        for(std::size_t at=0;at+8<=data.size();at+=8){std::uint32_t name=0;float priority=0;std::memcpy(&name,data.data()+at,4);std::memcpy(&priority,data.data()+at+4,4);
            const auto found=textures_.find(name);if(name && found!=textures_.end() && found->second.created)found->second.priority=std::clamp(priority,0.F,1.F);}break;
    case GlOperation::TexParameterfv:{
        auto* bound=bound_texture(u(0));if(!bound || u(1)!=0x1004){error(0x500);break;}auto& texture=*bound;const auto value=vector(4);for(unsigned i=0;i<4;++i)texture.border[i]=std::clamp(value[i],0.F,1.F);break;}
    default:error(0x502);break;
    }}catch(const std::invalid_argument&){error(0x501);}
    if(op==GlOperation::Color3f || op==GlOperation::Color4f || op==GlOperation::Color4fv || op==GlOperation::Color4dv)track_color();
    return 0;
}}
void metal_fence_relay(NativeOpenGlContext& native,std::shared_ptr<std::atomic<bool>> relay,bool flush){
    if(auto* gl=dynamic_cast<MetalGl*>(&native)){gl->fence_relay(std::move(relay),flush);return;}
    native.graphics_flush(true);relay->store(true,std::memory_order_release);
}
// 命令執行緒依序處理到時間戳時才編入當下的命令緩衝；其他後端同步取樣後直接完成。
void metal_timestamp_relay(NativeOpenGlContext& native,const std::shared_ptr<GraphicsTimestampFuture>& future){
    if(auto* gl=dynamic_cast<MetalGl*>(&native)){gl->timestamp_into(future);return;}
    future->value=native.graphics_timestamp();future->done.store(true,std::memory_order_release);
}
}
// MTLCreateSystemDefaultDevice 每個程序第一次呼叫約 50 ms；只為裝置列舉取名稱時改讀 IOKit。
// 單一 IOAccelerator 的 model 與 Metal 預設裝置的 name 相同（Apple Silicon 實測一致）；
// 多個加速器（預設裝置可能是其中任一個）或讀不到字串時回空，由呼叫端建立 Metal 裝置取得原值。
std::optional<std::pair<std::string,std::string>> metal_opengl_identity(){
    io_iterator_t iterator=IO_OBJECT_NULL;
    if(IOServiceGetMatchingServices(MACH_PORT_NULL,IOServiceMatching("IOAccelerator"),&iterator)!=KERN_SUCCESS)return std::nullopt;
    unsigned count=0;std::optional<std::string> model;
    while(const auto service=IOIteratorNext(iterator)){
        ++count;
        if(const auto value=IORegistryEntryCreateCFProperty(service,CFSTR("model"),kCFAllocatorDefault,0)){
            std::array<char,256> text{};
            if(CFGetTypeID(value)==CFStringGetTypeID() && CFStringGetCString(static_cast<CFStringRef>(value),text.data(),text.size(),kCFStringEncodingUTF8) && text[0])model=text.data();
            CFRelease(value);
        }
        IOObjectRelease(service);
    }
    IOObjectRelease(iterator);
    if(count!=1 || !model)return std::nullopt;
    return std::pair<std::string,std::string>{*model+" (Metal)","MacWin"};
}
std::optional<AdapterClockCalibration> adapter_clock_calibration(){@autoreleasepool{
    return calibrate_metal_clock(MTLCreateSystemDefaultDevice());
}}
std::optional<std::uint32_t> adapter_multisample_mask(std::uint32_t format){@autoreleasepool{
    const auto device=MTLCreateSystemDefaultDevice();
    if(!device)return std::nullopt;
    std::uint32_t mask=0;
    for(unsigned samples=2;samples<=16;++samples)
        if(metal_samples_supported(device,format,samples))mask|=1U<<samples;
    return mask;
}}
#include "metal_kmt_queue.inc"
std::shared_ptr<NativeOpenGlContext> make_metal_opengl(void* view,std::uint32_t w,std::uint32_t h){return std::make_shared<MetalGl>(view,w,h);}
std::shared_ptr<NativeOpenGlContext> make_metal_command_thread(std::shared_ptr<NativeOpenGlContext> inner,std::function<void(const std::string&)> on_error){
    return std::make_shared<MetalCommandThread>(std::move(inner),std::move(on_error));}
}
