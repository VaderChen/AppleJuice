#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <functional>
#include <vector>
namespace x64arm {
using ObjectSecurityFactory=std::function<std::vector<std::uint8_t>()>;
std::vector<std::uint8_t> shared_object_security(int descriptor,bool thread=false);
void set_shared_object_security(int descriptor,const std::vector<std::uint8_t>& security,bool thread=false);
struct SharedEventStorage;
class SharedEvent {
    std::shared_ptr<SharedEventStorage> storage_;
public:
    explicit SharedEvent(std::shared_ptr<SharedEventStorage> storage):storage_(std::move(storage)){}
    bool manual_reset() const noexcept;
    bool exclusive() const noexcept;
    bool signaled() const noexcept;
    std::uint32_t count() const noexcept;
    std::uint32_t maximum() const noexcept;
    bool same_object(const SharedEvent& other) const noexcept;
    std::uint32_t release(std::uint32_t increment,std::uint32_t* previous=nullptr,bool saturate=false);
    void set(bool value);
    // 取用一次訊號（原子操作，不需命名空間鎖）：auto-reset event 由已觸發換成未觸發、號誌計數減一；manual-reset event 只檢查。
    // 回傳是否取得。單一物件的等待不持命名空間鎖直接取用，可能落在鎖內「檢查→取用」之間：呼叫端一律以回傳值為準，取不到視為尚未就緒。
    [[nodiscard]] bool try_consume() noexcept;
    // 回復 try_consume 取得的訊號（WaitAll 未能全部取得時）：event 重新觸發、號誌加回一，並喚醒其他等待者。
    void restore_consumed();
    int lock_descriptor() const noexcept;
    int descriptor() const noexcept;
};
struct SharedEventLock {
    int descriptor{-1};
    explicit SharedEventLock(int value=-1);
    ~SharedEventLock();
    SharedEventLock(const SharedEventLock&)=delete;
    SharedEventLock& operator=(const SharedEventLock&)=delete;
};
struct OpenSharedEvent {std::shared_ptr<SharedEvent> event;std::uint32_t error{};bool existed{};};
OpenSharedEvent inherit_shared_event(const std::string& session,int descriptor);
OpenSharedEvent open_shared_event(const std::string& session,std::u16string name,bool create,bool manual,bool initial,const ObjectSecurityFactory& security={},bool exclusive=false);
// 計數訊號沿用 event 的命名空間、鎖、權限、生命週期與 SharedWake；獨立簽章防止物件類型混用。
OpenSharedEvent open_shared_semaphore(const std::string& session,std::u16string name,bool create,std::uint32_t initial,std::uint32_t maximum,const ObjectSecurityFactory& security={});
OpenSharedEvent inherit_shared_semaphore(const std::string& session,int descriptor);
struct SharedMutexStorage;
// 擁有者為宿主 PID（即客體 PID）與該程序的執行緒鍵；recursion 為 0 表示未持有。
struct SharedMutexState {std::uint64_t process{},thread{};std::uint32_t recursion{};bool abandoned{};};
class SharedMutex {
    std::shared_ptr<SharedMutexStorage> storage_;
public:
    explicit SharedMutex(std::shared_ptr<SharedMutexStorage> storage):storage_(std::move(storage)){}
    bool available_locked(std::uint64_t thread);
    // 不取命名空間鎖的可用性提示（等待預檢用）：正面結果仍須在鎖下以 available_locked 重查並取得。
    bool available_hint(std::uint64_t thread) noexcept;
    bool acquire_locked(std::uint64_t thread); // 回傳是否承接 abandoned ownership。
    std::uint32_t release_locked(std::uint64_t thread);
    // 最近 window_ns 內是否有其他執行緒（任何程序）探查這把鎖而拿不到：擁有者據此決定釋放時要不要走完整排程把時間讓出來。
    bool wanted_recently(std::uint64_t window_ns) const noexcept;
    // 私有模式：具名 mutex 只有建立它的程序使用時，擁有權留在該程序的本地狀態（不經命名空間鎖、ownership lease 與跨程序喚醒）。
    // begin_private 在只有本程序引用時標記；其他程序開啟同名物件時設定 promote 要求並等待（見 open_shared_mutex），
    // 擁有者程序在排程輪詢看到要求後把本地擁有權發布到共用頁，再以 end_private 解除標記。
    bool begin_private();
    bool promote_requested() const noexcept;
    void end_private();
    // service：等待期間約每毫秒呼叫一次，讓呼叫端處理其他程序送來的請求；對方可能正同步等待本程序回覆。
    void await_shared(const std::function<void()>& service={});
    SharedMutexState state_locked();
    void abandon(std::uint64_t thread);
    bool owned() const noexcept;
    void detach_handles(); // 保留執行緒 ownership lease，但最後的 handle 不再計入物件 references。
    int descriptor() const noexcept;
    int lock_descriptor() const noexcept;
};
struct OpenSharedMutex {std::shared_ptr<SharedMutex> mutex;std::uint32_t error{};bool existed{};};
OpenSharedMutex open_shared_mutex(const std::string& session,std::u16string name,bool create,std::uint64_t owner=0,std::uint32_t recursion=1,const ObjectSecurityFactory& security={},
                                  const std::function<void()>& service={});
OpenSharedMutex inherit_shared_mutex(const std::string& session,int descriptor);
}
