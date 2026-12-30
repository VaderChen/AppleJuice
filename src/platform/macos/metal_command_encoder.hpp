#pragma once
#import <Metal/Metal.h>
#import <objc/runtime.h>
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>

namespace x64arm {
// D3D12 描述元表（bindless）經 argument buffer 存取的資源不在 Metal 自動危害追蹤內，D3D12 屏障也不經過 Metal。
// D3D12 開始提交（或使用過描述元表）後，編碼執行緒的每個 encoder 先等待前一個 encoder 更新的 fence、結束時再更新，
// 依提交順序串接（D3D12 資源屏障的保守對應）。由 MetalGl 在開始編碼時設定；其他執行緒（呈現）不受影響。
inline thread_local __unsafe_unretained id<MTLFence> metal_encoder_chain=nil;
// 頂點階段另用一條 fence（metal_geometry_chain 不為 nil 時）：運算與複製同時更新兩條，繪製的頂點、片段階段各自更新一條。
// metal_geometry_overlap 為真時，下一個 pass 的頂點階段只等前面的頂點、運算與複製，不等前一個 pass 的片段階段。
inline thread_local __unsafe_unretained id<MTLFence> metal_geometry_chain=nil;
inline thread_local bool metal_geometry_overlap=false;
// 編碼器種類以類別快取：conformsToProtocol 逐一走訪協定清單（取樣約占命令執行緒 3.6%），每個 encoder 開始與結束各要判斷。
// 各種類只有少數實作類別（依裝置而定），記住最近見過的類別，未見過才查協定。
enum class MetalEncoderKind:std::uint8_t{other,render,compute,blit};
inline MetalEncoderKind metal_encoder_kind(id<MTLCommandEncoder> encoder){
    struct Seen{__unsafe_unretained Class type;MetalEncoderKind kind;};
    static thread_local std::array<Seen,8> seen{};static thread_local unsigned next=0;
    const Class type=object_getClass(encoder);
    for(const auto& entry:seen)if(entry.type==type)return entry.kind;
    const auto kind=[encoder conformsToProtocol:@protocol(MTLRenderCommandEncoder)]?MetalEncoderKind::render:
        [encoder conformsToProtocol:@protocol(MTLComputeCommandEncoder)]?MetalEncoderKind::compute:
        [encoder conformsToProtocol:@protocol(MTLBlitCommandEncoder)]?MetalEncoderKind::blit:MetalEncoderKind::other;
    seen[next++%seen.size()]={type,kind};return kind;
}
inline void metal_chain_wait(id<MTLCommandEncoder> encoder){
    if(!metal_encoder_chain || !encoder)return;
    switch(metal_encoder_kind(encoder)){
    case MetalEncoderKind::render:{
        const auto render=(id<MTLRenderCommandEncoder>)encoder;
        if(metal_geometry_chain)[render waitForFence:metal_geometry_chain beforeStages:MTLRenderStageVertex];
        [render waitForFence:metal_encoder_chain beforeStages:metal_geometry_chain && metal_geometry_overlap?MTLRenderStageFragment:MTLRenderStageVertex];break;}
    case MetalEncoderKind::compute:{
        const auto compute=(id<MTLComputeCommandEncoder>)encoder;
        if(metal_geometry_chain)[compute waitForFence:metal_geometry_chain];
        [compute waitForFence:metal_encoder_chain];break;}
    case MetalEncoderKind::blit:{
        const auto blit=(id<MTLBlitCommandEncoder>)encoder;
        if(metal_geometry_chain)[blit waitForFence:metal_geometry_chain];
        [blit waitForFence:metal_encoder_chain];break;}
    case MetalEncoderKind::other:break;
    }
}
inline void metal_chain_update(id<MTLCommandEncoder> encoder){
    if(!metal_encoder_chain || !encoder)return;
    switch(metal_encoder_kind(encoder)){
    case MetalEncoderKind::render:{
        const auto render=(id<MTLRenderCommandEncoder>)encoder;
        if(metal_geometry_chain)[render updateFence:metal_geometry_chain afterStages:MTLRenderStageVertex];
        [render updateFence:metal_encoder_chain afterStages:MTLRenderStageFragment];break;}
    case MetalEncoderKind::compute:{
        const auto compute=(id<MTLComputeCommandEncoder>)encoder;
        if(metal_geometry_chain)[compute updateFence:metal_geometry_chain];
        [compute updateFence:metal_encoder_chain];break;}
    case MetalEncoderKind::blit:{
        const auto blit=(id<MTLBlitCommandEncoder>)encoder;
        if(metal_geometry_chain)[blit updateFence:metal_geometry_chain];
        [blit updateFence:metal_encoder_chain];break;}
    case MetalEncoderKind::other:break;
    }
}
// Metal 同一個 command buffer 同時只能有一個 encoder。資源配置、
// 參數驗證及綁定皆可能丟出例外，必須在解開堆疊時一併結束 encoding。
class MetalEncoderScope final {
    id<MTLCommandEncoder> encoder_;
public:
    explicit MetalEncoderScope(id<MTLCommandEncoder> encoder):encoder_(encoder) {
        if (!encoder_) throw std::runtime_error("Metal command encoder 建立失敗");
        metal_chain_wait(encoder_);
    }
    MetalEncoderScope(const MetalEncoderScope&)=delete;
    MetalEncoderScope& operator=(const MetalEncoderScope&)=delete;
    ~MetalEncoderScope(){end();}
    id<MTLCommandEncoder> get()const noexcept{return encoder_;}
    void end() noexcept {if(encoder_){metal_chain_update(encoder_);[encoder_ endEncoding];encoder_=nil;}}
};

// 來源為上傳專用的快照，與全部目的緩衝分離。只合併互不重疊的寫入，
// 以固定上限限制範圍檢查成本。目的物件由命令批次持有至 GPU 完成。
class MetalUploadBatch final {
    struct Range {const void* buffer;std::uint64_t first,last;};
    std::array<Range,16> ranges_{};
    std::size_t used_{};
    std::optional<MetalEncoderScope> scope_;
    bool independent(const Range& next)const noexcept{
        if(used_==ranges_.size())return false;
        for(std::size_t i=0;i<used_;++i){
            const auto& other=ranges_[i];
            if(other.buffer==next.buffer && other.first<next.last && next.first<other.last)return false;
        }
        return true;
    }
public:
    std::uint64_t encoders{},joined{};
    void end()noexcept{scope_.reset();used_=0;}
    template<class Begin,class Copy>
    void write(bool allow,id<MTLBuffer> destination,std::uint32_t offset,std::size_t bytes,Begin&& begin,Copy&& copy){
        const Range next{(__bridge const void*)destination,offset,offset+std::uint64_t{bytes}};
        const bool reuse=allow && scope_ && independent(next);
        if(!reuse){
            end();
            // begin 可先提交前一批，呼叫時本批須尚未開啟。
            auto encoder=begin();
            scope_.emplace(encoder);
            ++encoders;
        }
        try{
            copy((id<MTLBlitCommandEncoder>)scope_->get(),!reuse);
        }catch(...){end();throw;}
        if(reuse)++joined;
        if(allow)ranges_[used_++]=next;
        else end();
    }
};
// 連續的 GPU 複製共用一個 blit encoder：每個 encoder 在 CPU 與 GPU 都有起訖成本，也各要等待並更新一次串接 fence。
// 只合併彼此沒有「寫入重疊」的複製；重疊時先結束目前的 encoder，順序由 encoder 之間的資源追蹤／fence 保證。
// 重疊以實體範圍判斷，不看物件：同一堆積上的放置資源、同一塊宿主記憶體的不同緩衝都能比出別名。
class MetalCopyBatch final {
public:
    // space 相同的兩筆以 [first,last) 比較；同一貼圖物件改比層級、切片與區域。
    struct Access {
        const void* space{};std::uint64_t first{},last{};
        const void* texture{};std::uint32_t level{},slice{};std::array<std::uint32_t,6> box{};
        bool write{};
        bool conflicts(const Access& other)const noexcept{
            if((!write && !other.write) || space!=other.space)return false;
            if(texture && texture==other.texture){
                if(level!=other.level || slice!=other.slice)return false;
                for(unsigned i=0;i<3;++i)if(box[i]>=other.box[i+3] || other.box[i]>=box[i+3])return false;
                return true;
            }
            return first<other.last && other.first<last;
        }
    };
private:
    std::array<Access,64> used_{};
    std::size_t count_{};
    std::optional<MetalEncoderScope> scope_;
public:
    std::uint64_t encoders{},joined{};
    void end()noexcept{scope_.reset();count_=0;}
    // begin 會先結束進行中的 encoder（可能提交前一批），再建立新的；丟出例外時沒有 encoder 開著。
    template<class Begin>
    id<MTLBlitCommandEncoder> encoder(bool allow,const std::array<Access,2>& next,Begin&& begin){
        bool reuse=allow && scope_ && count_+next.size()<=used_.size();
        for(std::size_t i=0;reuse && i<count_;++i)for(const auto& access:next)if(access.conflicts(used_[i])){reuse=false;break;}
        if(reuse)++joined;
        else{end();scope_.emplace(begin());++encoders;}
        if(allow)for(const auto& access:next)used_[count_++]=access;
        return (id<MTLBlitCommandEncoder>)scope_->get();
    }
};
}
