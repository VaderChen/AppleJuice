#import "metal_hud.hpp"
#import <AppKit/AppKit.h>
#include "x64arm/performance_hud.hpp"
#include "../../services/child_presentation_options.hpp"
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
#include <fcntl.h>
#include <mutex>
#include <sys/stat.h>
#include <unistd.h>

// 執行中切換 Metal 效能 HUD。Launcher 每次切換都以原子取代寫出顯示設定快照（X64ARM_PRESENTATION_OPTIONS），
// 這裡監看該檔所在目錄的變更事件，重新讀取本程式的旗標，再改寫已登記圖層的 developerHUDProperties。
// 沒有事件時不喚醒、不輪詢；圖層屬性只在主執行緒更動。
namespace x64arm {
namespace {
struct HudState {
    std::mutex mutex;
    NSHashTable<CAMetalLayer*>* layers=[NSHashTable weakObjectsHashTable];
    std::filesystem::path program,snapshot;
    dispatch_source_t source{};
    struct timespec modified{};
    ino_t inode{};
    bool enabled{},changed{}; // changed：啟動後切換過；未切換時圖層維持系統依啟動環境決定的狀態。
};
HudState& hud_state(){static auto* const state=new HudState;return *state;}

// 系統只在程序啟動就要求 HUD 時載入 HUD 元件，之後單改圖層屬性不會出現；首次開啟時補載入。
// 沒開過 HUD 的程式不載入，維持零成本。只在主執行緒呼叫。
bool load_hud_library(){
    static const bool loaded=[]{
        if(std::getenv("MTL_HUD_ENABLED"))return true; // 啟動時已開啟。
        ::setenv("MTL_HUD_ENABLED","1",1);
        if(::dlopen("/usr/lib/libMTLHud.dylib",RTLD_NOW))return true;
        std::fprintf(stderr,"metal_hud_live=unavailable %s\n",::dlerror());return false;
    }();
    return loaded;
}

void apply(CAMetalLayer* layer,bool enabled){
    if(@available(macOS 13.0,*))layer.developerHUDProperties=enabled?@{@"mode":@"default"}:@{@"mode":@"disabled"};
}

void reload(){
    auto& state=hud_state();
    struct stat info{};
    if(::stat(state.snapshot.c_str(),&info)!=0)return;
    NSArray<CAMetalLayer*>* layers=nil;bool enabled=false;
    {
        const std::lock_guard lock(state.mutex);
        // 同目錄其他檔案的寫入也會觸發事件；快照本身沒換就不必解析。
        if(info.st_ino==state.inode && info.st_mtimespec.tv_sec==state.modified.tv_sec && info.st_mtimespec.tv_nsec==state.modified.tv_nsec)return;
        state.inode=info.st_ino;state.modified=info.st_mtimespec;
        const auto options=detail::child_presentation_options(state.program);
        if(!options || options->hud==state.enabled)return;
        enabled=state.enabled=options->hud;state.changed=true;layers=state.layers.allObjects;
    }
    std::fprintf(stderr,"metal_hud_live=%u layers=%zu\n",enabled?1U:0U,static_cast<std::size_t>(layers.count));
    dispatch_async(dispatch_get_main_queue(),^{
        if(enabled && !load_hud_library())return;
        for(CAMetalLayer* layer in layers)apply(layer,enabled);
    });
}
}

void metal_hud_register(CAMetalLayer* layer){
    if(!layer)return;
    auto& state=hud_state();
    const std::lock_guard lock(state.mutex);
    [state.layers addObject:layer];
    if(state.changed)apply(layer,state.enabled);
}

void watch_performance_hud(const std::filesystem::path& program){
    const auto* path=std::getenv("X64ARM_PRESENTATION_OPTIONS");
    if(!path || !*path)return;
    auto& state=hud_state();
    if(state.source)return;
    state.snapshot=path;
    std::error_code error;state.program=std::filesystem::absolute(program,error);if(error)state.program=program;
    const auto* initial=std::getenv("X64ARM_METAL_HUD");
    state.enabled=initial && std::string_view(initial)=="1";
    struct stat info{};
    if(::stat(state.snapshot.c_str(),&info)==0){state.inode=info.st_ino;state.modified=info.st_mtimespec;}
    const int directory=::open(state.snapshot.parent_path().c_str(),O_EVTONLY|O_CLOEXEC);
    if(directory<0)return;
    state.source=dispatch_source_create(DISPATCH_SOURCE_TYPE_VNODE,static_cast<uintptr_t>(directory),DISPATCH_VNODE_WRITE,
                                        dispatch_get_global_queue(QOS_CLASS_UTILITY,0));
    if(!state.source){::close(directory);return;}
    dispatch_source_set_event_handler(state.source,^{@autoreleasepool{reload();}});
    dispatch_source_set_cancel_handler(state.source,^{::close(directory);});
    dispatch_resume(state.source);
}
}
