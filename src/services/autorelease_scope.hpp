#pragma once

#include <pthread.h>

extern "C" {void* objc_autoreleasePoolPush(void);void objc_autoreleasePoolPop(void*);} // Objective-C 執行階段的公開入口。

namespace x64arm::detail {

// 宿主自建執行緒與 worker 沒有事件迴圈，也就沒有人清空自動釋放池：呼叫 Metal／Foundation 時產生的暫時物件會累積到執行緒結束。
// 長時間執行的迴圈每處理一批工作就要包一層；主執行緒的池由事件迴圈管理，不另外建立。
class AutoreleaseScope {
    void* token_{::pthread_main_np()?nullptr:objc_autoreleasePoolPush()};
public:
    AutoreleaseScope()=default;
    AutoreleaseScope(const AutoreleaseScope&)=delete;
    AutoreleaseScope& operator=(const AutoreleaseScope&)=delete;
    ~AutoreleaseScope(){drain();}
    // 提前清空：需要在離開範圍之前（例如回報工作完成之前）就釋放時使用。
    void drain(){if(token_)objc_autoreleasePoolPop(token_);token_=nullptr;}
};

}
