#include "x64arm/native_vulkan.hpp"
#include "gui_timing.hpp"
#include "metal_texture_prelude.hpp"
#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import "metal_hud.hpp"
#import "metal_gpu_pace.hpp"
#import <QuartzCore/CAMetalLayer.h>
#import <QuartzCore/CATransaction.h>
#import <objc/runtime.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

// 呈現時間紀錄（--presentation-timing）：drawable 由 MoltenVK 取得與呈現，這裡在取得時記一次提交並掛上屏回呼，
// 量測工具才有實際上屏時刻；未啟用紀錄時與一般 CAMetalLayer 相同。
@interface X64ARMVulkanTimedLayer : CAMetalLayer
@end
@implementation X64ARMVulkanTimedLayer {
    std::shared_ptr<x64arm::macos_detail::GuiTiming> _timing;
    std::uint64_t _surface;
    std::atomic<std::uint64_t> _frame;
}
- (instancetype)init {
    if((self=[super init])){_timing=x64arm::macos_detail::gui_timing();_surface=_timing?_timing->surface():0;}
    return self;
}
- (id<CAMetalDrawable>)nextDrawable {
    id<CAMetalDrawable> drawable=[super nextDrawable];
    if(drawable)x64arm::count_host_present();
    if(drawable && _timing){
        const auto timing=_timing;const auto surface=_surface;const auto frame=_frame.fetch_add(1,std::memory_order_relaxed)+1;
        const auto size=self.drawableSize;const auto width=static_cast<std::uint32_t>(size.width),height=static_cast<std::uint32_t>(size.height);
        const auto now=CACurrentMediaTime();
        timing->frame("submitted",surface,frame,width,height,now,now);
        [drawable addPresentedHandler:^(id<MTLDrawable> shown){timing->frame("presented",surface,frame,width,height,now,now,shown.presentedTime);}];
    }
    return drawable;
}
@end

namespace x64arm {
namespace {
std::unordered_map<void*,std::weak_ptr<NativeVulkanSurface>> window_layers;
class MetalVulkanSurface final:public NativeVulkanSurface {
    NSView* __strong view_{};
    CALayer* __strong previous_{};
    CAMetalLayer* __strong layer_{};
    BOOL wanted_{},managed_{};
public:
    explicit MetalVulkanSurface(const VulkanWindow& window){@autoreleasepool{
        if(window.view && !NSThread.isMainThread)throw std::runtime_error("Vulkan 視窗層必須在主執行緒建立");
        layer_=[X64ARMVulkanTimedLayer layer];layer_.device=MTLCreateSystemDefaultDevice();
        if(!layer_.device)throw std::runtime_error("Vulkan 視窗層沒有可用 Metal 裝置");
        layer_.pixelFormat=MTLPixelFormatBGRA8Unorm;layer_.framebufferOnly=NO;metal_hud_register(layer_);
        view_=(__bridge NSView*)window.view;
        if(view_){
            previous_=view_.layer;wanted_=view_.wantsLayer;
            if([view_ respondsToSelector:NSSelectorFromString(@"setOpenGLManaged:")]){
                managed_=[[view_ valueForKey:@"openGLManaged"] boolValue];[view_ setValue:@YES forKey:@"openGLManaged"];
            }
            view_.wantsLayer=YES;view_.layer=layer_;
        }
        resize(window.width,window.height);
    }}
    ~MetalVulkanSurface()override{@autoreleasepool{
        if(view_ && view_.layer==layer_){
            view_.layer=previous_;view_.wantsLayer=wanted_;
            if([view_ respondsToSelector:NSSelectorFromString(@"setOpenGLManaged:")])[view_ setValue:@(managed_) forKey:@"openGLManaged"];
            [view_ setNeedsDisplay:YES];
        }
        if(view_){const auto key=(__bridge void*)view_;const auto found=window_layers.find(key);if(found!=window_layers.end() && found->second.expired())window_layers.erase(found);}
    }}
    void* layer()const override{return (__bridge void*)layer_;}
    void resize(std::uint32_t width,std::uint32_t height)override{@autoreleasepool{
        const auto size=CGSizeMake(std::max(1U,width),std::max(1U,height));
        if(CGSizeEqualToSize(layer_.drawableSize,size) && (!view_ || CGRectEqualToRect(layer_.frame,view_.bounds)))return;
        [CATransaction begin];[CATransaction setDisableActions:YES];
        if(view_)layer_.frame=view_.bounds;
        layer_.drawableSize=size;
        [CATransaction commit];
    }}
};
}
std::shared_ptr<NativeVulkanSurface> make_native_vulkan_surface(const VulkanWindow& window){
    if(window.view)if(const auto found=window_layers.find(window.view);found!=window_layers.end())if(auto shared=found->second.lock()){shared->resize(window.width,window.height);return shared;}
    auto result=std::make_shared<MetalVulkanSurface>(window);if(window.view)window_layers[window.view]=result;return result;
}

namespace {
using LibrarySync=id<MTLLibrary>(*)(id,SEL,NSString*,MTLCompileOptions*,NSError**);
using LibraryAsync=void(*)(id,SEL,NSString*,MTLCompileOptions*,MTLNewLibraryCompletionHandler);
LibrarySync library_sync{};LibraryAsync library_async{};
// SPIRV-Cross 的 NoContraction 輔助函式：上游以 [[clang::optnone]] 加 fma 避免與相鄰運算融合，但 optnone 同時禁止內嵌
//（離線量測 1200 個相依運算約慢 15.6 倍）。改成內嵌並以 Metal 浮點 pragma 關閉融合，仍逐運算捨入；
// 引擎自己的 SPIRV-Cross 以 cmake/SpirvCrossPreciseHelpers.cmake 做同一項修改。文字不符（其他版本）時保持原樣。
NSString* inline_precise_helpers(NSString* source){
    if(!source || [source rangeOfString:@"[[clang::optnone]]" options:NSLiteralSearch].location==NSNotFound)return source;
    static NSArray<NSArray<NSString*>*>* const rules=[]{
        NSString* const strict=@"\n{\n#pragma METAL fp math_mode(safe)\n#pragma METAL fp contract(off)\n";
        NSMutableArray<NSArray<NSString*>*>* list=[NSMutableArray array];
        const auto scalar=[&](NSString* name,NSString* fused,NSString* plain){
            NSString* const head=[NSString stringWithFormat:@"T %@(T l, T r)",name];
            [list addObject:@[[NSString stringWithFormat:@"[[clang::optnone]] %@\n{\n    return %@;",head,fused],
                              [NSString stringWithFormat:@"inline %@%@    return %@;",head,strict,plain]]];
        };
        scalar(@"spvFAdd",@"fma(T(1), l, r)",@"l + r");scalar(@"spvFSub",@"fma(T(-1), r, l)",@"l - r");scalar(@"spvFMul",@"fma(l, r, T(0))",@"l * r");
        for(NSString* head in @[@"vec<T, Cols> spvFMulVectorMatrix(vec<T, Rows> v, matrix<T, Cols, Rows> m)",
                                @"vec<T, Rows> spvFMulMatrixVector(matrix<T, Cols, Rows> m, vec<T, Cols> v)",
                                @"matrix<T, RCols, LRows> spvFMulMatrixMatrix(matrix<T, LCols, LRows> l, matrix<T, RCols, RRows> r)"])
            [list addObject:@[[NSString stringWithFormat:@"[[clang::optnone]] %@\n{\n",head],[NSString stringWithFormat:@"inline %@%@",head,strict]]];
        return [list copy];
    }();
    NSMutableString* result=[source mutableCopy];
    for(NSArray<NSString*>* rule in rules)
        [result replaceOccurrencesOfString:rule[0] withString:rule[1] options:NSLiteralSearch range:NSMakeRange(0,result.length)];
    static const bool trace=std::getenv("X64ARM_TRACE_VULKAN")!=nullptr;
    if(trace)std::fprintf(stderr,"[vulkan] 精確運算輔助函式內嵌 長度 %lu→%lu 剩餘 optnone=%d\n",static_cast<unsigned long>(source.length),static_cast<unsigned long>(result.length),
        [result rangeOfString:@"[[clang::optnone]]" options:NSLiteralSearch].location!=NSNotFound);
    return result;
}
// 診斷：與 D3D 著色器相同，X64ARM_METAL_DUMP_KEYS=* 與 X64ARM_METAL_DUMP_DIR=<目錄> 保存 MoltenVK 送來的原文（檔名含語言版本與內容雜湊），供離線比對編譯時間與產碼。
void dump_vulkan_msl(NSString* source,MTLCompileOptions* options){
    static const char* folder=[]()->const char*{const char* keys=std::getenv("X64ARM_METAL_DUMP_KEYS");return keys && std::string_view(keys)=="*"?std::getenv("X64ARM_METAL_DUMP_DIR"):nullptr;}();if(!folder || !*folder)return;
    @autoreleasepool{
        const char* text=source.UTF8String;if(!text)return;
        const std::size_t size=std::strlen(text);std::uint64_t hash=UINT64_C(1469598103934665603);
        for(std::size_t i=0;i<size;++i){hash^=static_cast<std::uint8_t>(text[i]);hash*=UINT64_C(1099511628211);}
        long math=-1;if(@available(macOS 15.0,*))math=static_cast<long>(options.mathMode);
        char name[96];std::snprintf(name,sizeof name,"/%lx-m%ld-i%d-%016llx.metal",static_cast<unsigned long>(options.languageVersion),math,options.preserveInvariance?1:0,static_cast<unsigned long long>(hash));
        if(auto* out=std::fopen((std::string(folder)+name).c_str(),"wb")){std::fwrite(text,1,size,out);std::fclose(out);}
    }
}
id<MTLLibrary> new_library_sync(id device,SEL selector,NSString* source,MTLCompileOptions* options,NSError** error){
    dump_vulkan_msl(source,options);NSString* const text=inline_precise_helpers(source);
    NSString* const prepared=metal_prelude_source(text,options);
    if(prepared)if(id<MTLLibrary> library=library_sync(device,selector,prepared,options,nil)){metal_prelude_result(true,true);return library;}
    id<MTLLibrary> library=library_sync(device,selector,text,options,error);if(prepared && library)metal_prelude_result(false,true);
    return library;
}
void new_library_async(id device,SEL selector,NSString* source,MTLCompileOptions* options,MTLNewLibraryCompletionHandler handler){
    dump_vulkan_msl(source,options);NSString* const text=inline_precise_helpers(source);
    NSString* const prepared=metal_prelude_source(text,options);
    if(!prepared){library_async(device,selector,text,options,handler);return;}
    library_async(device,selector,prepared,options,^(id<MTLLibrary> library,NSError* failure){
        if(library){metal_prelude_result(true,true);handler(library,failure);return;}
        library_async(device,selector,text,options,^(id<MTLLibrary> original,NSError* reason){if(original)metal_prelude_result(false,true);handler(original,reason);});
    });
}
}
void install_native_vulkan_shader_helpers(){
    static std::once_flag once;
    std::call_once(once,[]{@autoreleasepool{
        if(const char* setting=std::getenv("X64ARM_VULKAN_PRECISE_INLINE");setting && std::string_view(setting)=="0")return;
        const id<MTLDevice> device=MTLCreateSystemDefaultDevice();if(!device)return;
        const Class type=object_getClass(device);
        // 只在這個裝置類別上覆寫；方法若繼承自父類別，先加一份再換，不影響其他類別。
        const auto replace=[&](SEL selector,IMP replacement)->IMP{
            const Method method=class_getInstanceMethod(type,selector);if(!method)return nullptr;
            const IMP original=method_getImplementation(method);
            if(!class_addMethod(type,selector,replacement,method_getTypeEncoding(method)))method_setImplementation(method,replacement);
            return original;
        };
        // 先取得原實作再換入，其他執行緒看到新實作時轉呼叫的目標已經有效。
        const SEL sync=@selector(newLibraryWithSource:options:error:),async=@selector(newLibraryWithSource:options:completionHandler:);
        if(const Method method=class_getInstanceMethod(type,sync)){library_sync=reinterpret_cast<LibrarySync>(method_getImplementation(method));replace(sync,reinterpret_cast<IMP>(new_library_sync));}
        if(const Method method=class_getInstanceMethod(type,async)){library_async=reinterpret_cast<LibraryAsync>(method_getImplementation(method));replace(async,reinterpret_cast<IMP>(new_library_async));}
    }});
}
}
