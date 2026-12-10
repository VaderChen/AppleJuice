#pragma once
// socket 閒置監看：協調者等待中的 socket（WSAEventSelect／WSAAsyncSelect 監看、重疊收送與連線、AcceptEx、select／WSAPoll）
// 以 kqueue 邊緣觸發登記，兩種用途共用同一份登記：
//   變化偵測：登記並完整輪詢一次之後，只要 kqueue 沒有新事件、客體也沒有新的 Winsock 呼叫，socket 的就緒狀態就不會變，
//             排程的每一輪都可以略過網路輪詢（poll／recvmsg／select），不論協調者是被什麼叫醒的。
//   閒置喚醒：全部客體執行緒都在等待時，由獨立宿主執行緒在核心等待 kqueue，事件到達即叫醒協調者，不必每毫秒短輪詢。
// 協調者的呼叫順序：
//   1. prepare()：登記這次要等的描述元（移除不再需要的）並清空累積事件。
//   2. 呼叫端做一次不節流的完整輪詢並重跑排程；要等的描述元沒變就 begin_quiet()。prepare 之前已到達的資料由這次輪詢
//      看見，之後到達的留在 kqueue。
//   3. 之後每輪排程以 poll_state() 決定：Skip（沒有變化，略過網路輪詢）、Changed（有 socket 事件：結束安靜狀態並立即完整
//      輪詢，之後重新 prepare）、Normal（照常輪詢：不在安靜狀態、客體做過 Winsock 呼叫，或到了定期複查的時間）。
//   4. 閒置時 arm()：監看執行緒開始阻塞在 kevent；第一個事件叫醒協調者一次後回到待命。協調者在 GUI 事件等待時由呼叫端給的
//      程序內喚醒叫醒（不驚動 session 內其他程序）；在共用喚醒上等待時推進共用喚醒世代。協調者醒來後 disarm()。
// 登記在安靜狀態期間保留：客體沒有 Winsock 呼叫就不會關閉或新建 socket，描述元編號不會被重用；每次 prepare 都重新登記。
// 推進共用喚醒會叫醒 session 內所有閒置程序，之後有一段靜默期不再 prepare（見 may_prepare），由呼叫端沿用短輪詢；
// 武裝後很快就有 socket 事件（流量密集）時呼叫端以 defer() 進入同一段靜默期。prepare 加上隨後的完整輪詢比一次短輪詢貴：
// 安靜狀態很快就失效（客體頻繁呼叫 Winsock，或 socket 事件密集）時，下一次 prepare 的間隔逐次加倍（4 ms 起、上限 128 ms），
// 安靜狀態維持 20 ms 以上才歸零。
// 安靜狀態下每 50 ms 仍照常輪詢一次：活動計數沒有涵蓋到的途徑（例如以檔案 API 讀寫 socket）最多晚這段時間被發現。
// 程序內唯一、刻意不解構（程序結束時宿主執行緒可能仍在等待）。
#if defined(__APPLE__)
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <utility>
#include <vector>
#include <fcntl.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <sys/event.h>
#include <sys/time.h>
#include <unistd.h>
#include "x64arm/shared_wake.hpp"

namespace x64arm {
class SocketIdleWatch {
public:
    // descriptor 的可讀（資料、連線、對端關閉與錯誤）一律監看；write：另監看可寫（連線完成、送出緩衝釋出）；
    // state：資料報 socket 的共享佇列狀態檔（其他程序放入資料報時改寫），沒有時為 -1。
    struct Interest {int descriptor{-1};bool write{};int state{-1};};
    enum class Poll {Normal,Skip,Changed};
    static SocketIdleWatch* get(const std::shared_ptr<SharedWake>& wake){
        if(!wake)return nullptr;
        static std::mutex lock;
        const std::lock_guard guard(lock);
        auto* instance=instance_.load(std::memory_order_acquire);
        if(!instance){instance=new SocketIdleWatch(wake);instance_.store(instance,std::memory_order_release);}
        return instance->wake_==wake && instance->queue_>=0?instance:nullptr;
    }
    // 已建立的實例（尚未用到時為空）；只供協調者查詢安靜狀態。
    static SocketIdleWatch* current() noexcept {
        auto* instance=instance_.load(std::memory_order_acquire);return instance && instance->queue_>=0?instance:nullptr;
    }
    // 回傳 false：有描述元無法登記，或監看執行緒尚未離開上一次等待；呼叫端這次沿用短輪詢。
    bool prepare(std::span<const Interest> interests){
        end_quiet();valid_=false;
        // 上一次登記之後沒有進入安靜狀態（完整輪詢就有事要做）：同樣視為很快失效。
        if(awaiting_quiet_)backoff_=std::clamp<std::int64_t>(backoff_*2,short_ns,backoff_limit_ns);
        awaiting_quiet_=false;prepare_after_=now_ns()+backoff_;
        {
            std::unique_lock lock(mutex_);
            if(armed_){armed_=false;if(waiting_)trigger();}
            if(!idle_.wait_for(lock,std::chrono::milliseconds(2),[&]{return !waiting_;}))return false;
        }
        std::vector<Key> wanted;if(!keys(interests,wanted))return false;
        std::vector<struct kevent> changes;changes.reserve(registered_.size()+wanted.size());
        for(const auto& old:registered_){
            if(std::binary_search(wanted.begin(),wanted.end(),old))continue;
            struct kevent change{};EV_SET(&change,static_cast<std::uintptr_t>(old.first),old.second,EV_DELETE|EV_RECEIPT,0,0,nullptr);changes.push_back(change);
        }
        for(const auto& key:wanted){
            struct kevent change{};
            EV_SET(&change,static_cast<std::uintptr_t>(key.first),key.second,EV_ADD|EV_CLEAR|EV_RECEIPT,
                   key.second==EVFILT_VNODE?NOTE_WRITE|NOTE_EXTEND|NOTE_ATTRIB:0,0,nullptr);
            changes.push_back(change);
        }
        bool ok=true;
        if(!changes.empty()){
            // EV_RECEIPT：每項變更各回一筆結果，不取出待處理事件。移除失敗（描述元已關閉）不影響；登記失敗就不交給監看。
            std::vector<struct kevent> receipts(changes.size());
            const int count=::kevent(queue_,changes.data(),static_cast<int>(changes.size()),receipts.data(),static_cast<int>(receipts.size()),nullptr);
            if(count<0)ok=false;
            else for(int i=0;i<count;++i){
                const auto& receipt=receipts[static_cast<std::size_t>(i)];
                if(!(receipt.flags&EV_ERROR) || !receipt.data)continue;
                if(std::binary_search(wanted.begin(),wanted.end(),Key{static_cast<int>(receipt.ident),receipt.filter}))ok=false;
            }
        }
        registered_=std::move(wanted);
        // 清空累積的事件（含重新登記時對仍可讀描述元補發的那一次、以及未取走的解除事件）。
        (void)drain();dirty_.store(false,std::memory_order_release);
        if(ok)prepared_.fetch_add(1,std::memory_order_relaxed);
        valid_=ok;awaiting_quiet_=ok;return ok;
    }
    // 現在是否可以 prepare：不在失效退避與靜默期（quiet_ns：推進共用喚醒或 defer() 之後的時間）內。
    bool may_prepare(std::int64_t quiet_ns) const noexcept {
        const auto now=now_ns(),since=quiet_since_.load(std::memory_order_relaxed);
        return now>=prepare_after_ && (!since || now-since>=quiet_ns);
    }
    // 這次要等的描述元是否與登記的相同：完整輪詢若完成了部分作業（例如 AcceptEx 接受連線後改等資料），要等的描述元
    // 會改變，呼叫端須重新 prepare。
    bool registered(std::span<const Interest> interests) const {
        std::vector<Key> wanted;return valid_ && keys(interests,wanted) && wanted==registered_;
    }
    // 安靜狀態：登記之後已完整輪詢過一次。activity 是客體 Winsock 呼叫的計數，改變即失效。
    void begin_quiet(std::uint64_t activity) noexcept {
        if(!valid_)return;
        const auto now=now_ns();
        quiet_=true;awaiting_quiet_=false;quiet_activity_=activity;quiet_begin_=now;quiet_review_=now+review_ns;
    }
    void end_quiet() noexcept {
        if(!quiet_)return;
        quiet_=false;
        const auto now=now_ns(),lasted=now-quiet_begin_;
        if(lasted<short_ns)backoff_=std::clamp<std::int64_t>(backoff_*2,short_ns,backoff_limit_ns);
        else if(lasted>=settled_ns)backoff_=0;
        prepare_after_=now+backoff_;
    }
    bool quiet(std::uint64_t activity) const noexcept {return quiet_ && quiet_activity_==activity;}
    // 每輪排程在網路輪詢之前呼叫一次。
    Poll poll_state(std::uint64_t activity){
        if(!quiet_)return Poll::Normal;
        if(quiet_activity_!=activity){end_quiet();return Poll::Normal;}
        if(changed()){end_quiet();changes_.fetch_add(1,std::memory_order_relaxed);return Poll::Changed;}
        if(const auto now=now_ns();now>=quiet_review_){quiet_review_=now+review_ns;return Poll::Normal;}
        skipped_.fetch_add(1,std::memory_order_relaxed);return Poll::Skip;
    }
    // GUI 抽取（pump_gui_network）用：與 poll_state 相同的判定，但不消耗定期複查（複查留給排程輪詢的完整網路輪詢）。
    Poll pump_state(std::uint64_t activity){
        if(!quiet_)return Poll::Normal;
        if(quiet_activity_!=activity){end_quiet();return Poll::Normal;}
        if(changed()){end_quiet();changes_.fetch_add(1,std::memory_order_relaxed);return Poll::Changed;}
        skipped_.fetch_add(1,std::memory_order_relaxed);return Poll::Skip;
    }
    // local 非空：事件到達時改呼叫它（在監看執行緒上執行，須可從任意執行緒呼叫），不推進共用喚醒。
    // 回傳 false：監看執行緒尚未離開上一次等待，或它已取走尚未處理的 socket 事件；呼叫端不要等待，重跑排程。
    bool arm(std::function<void()> local={}){
        {
            std::unique_lock lock(mutex_);
            if(!idle_.wait_for(lock,std::chrono::milliseconds(2),[&]{return !waiting_;}))return false;
            if(dirty_.load(std::memory_order_acquire))return false;
            armed_=true;local_=std::move(local);
        }
        start_.notify_one();
        return true;
    }
    // 回傳這次武裝是否已因 socket 事件叫醒過協調者。
    bool disarm(){
        std::function<void()> local;
        const std::lock_guard lock(mutex_);
        local.swap(local_);
        if(!armed_)return true;
        armed_=false;if(waiting_)trigger();
        return false;
    }
    // 進入靜默期（起點記在 quiet_since_，推進共用喚醒時也會設定）。
    void defer() noexcept {quiet_since_.store(now_ns(),std::memory_order_relaxed);deferred_.fetch_add(1,std::memory_order_relaxed);}
    static std::int64_t now_ns() noexcept {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    // 診斷（執行緒傾印列出）：完成登記、略過網路輪詢、偵測到 socket 變化、因 socket 事件叫醒（其中推進共用喚醒）
    // 與進入靜默期的次數。
    struct Counters {std::uint64_t prepared{},skipped{},changes{},fired{},notified{},deferred{};};
    static Counters counters() noexcept {
        return {prepared_.load(std::memory_order_relaxed),skipped_.load(std::memory_order_relaxed),changes_.load(std::memory_order_relaxed),
                fired_.load(std::memory_order_relaxed),notified_.load(std::memory_order_relaxed),deferred_.load(std::memory_order_relaxed)};
    }
    SocketIdleWatch(const SocketIdleWatch&)=delete;SocketIdleWatch& operator=(const SocketIdleWatch&)=delete;
private:
    using Key=std::pair<int,std::int16_t>;
    static constexpr std::uintptr_t release_ident=1;
    static constexpr std::int64_t review_ns=50'000'000,short_ns=4'000'000,settled_ns=20'000'000,backoff_limit_ns=128'000'000;
    static bool keys(std::span<const Interest> interests,std::vector<Key>& wanted){
        wanted.reserve(interests.size()*2);
        for(const auto& item:interests){
            if(item.descriptor<0)return false;
            wanted.emplace_back(item.descriptor,static_cast<std::int16_t>(EVFILT_READ));
            if(item.write)wanted.emplace_back(item.descriptor,static_cast<std::int16_t>(EVFILT_WRITE));
            if(item.state>=0)wanted.emplace_back(item.state,static_cast<std::int16_t>(EVFILT_VNODE));
        }
        std::sort(wanted.begin(),wanted.end());wanted.erase(std::unique(wanted.begin(),wanted.end()),wanted.end());
        return true;
    }
    explicit SocketIdleWatch(std::shared_ptr<SharedWake> wake):wake_(std::move(wake)){
        queue_=::kqueue();if(queue_<0)return;
        (void)::fcntl(queue_,F_SETFD,FD_CLOEXEC);
        struct kevent control{};EV_SET(&control,release_ident,EVFILT_USER,EV_ADD|EV_CLEAR,0,0,nullptr);
        if(::kevent(queue_,&control,1,nullptr,0,nullptr)<0){::close(queue_);queue_=-1;return;}
        try{std::thread([this]{run();}).detach();}catch(const std::system_error&){::close(queue_);queue_=-1;}
    }
    // 持 mutex_ 呼叫：讓阻塞中的 kevent 返回。
    void trigger() noexcept {
        struct kevent release{};EV_SET(&release,release_ident,EVFILT_USER,0,NOTE_TRIGGER,0,nullptr);
        (void)::kevent(queue_,&release,1,nullptr,0,nullptr);
    }
    // 協調者：不等待地取走累積事件，回傳其中是否有 socket 事件。已解除但尚未離開 kevent 的監看執行緒可能同時在取事件：
    // 它取到的 socket 事件記在 dirty_；這裡若取走了叫它返回的解除事件就補發一次。
    bool drain() noexcept {
        std::array<struct kevent,32> pending{};const timespec immediate{};bool real=false,released=false;
        for(;;){
            const int count=::kevent(queue_,nullptr,0,pending.data(),static_cast<int>(pending.size()),&immediate);
            if(count<=0)break;
            for(int i=0;i<count;++i)(pending[static_cast<std::size_t>(i)].filter==EVFILT_USER?released:real)=true;
        }
        if(released){const std::lock_guard lock(mutex_);if(waiting_ && !armed_)trigger();}
        return real;
    }
    bool changed() noexcept {
        const bool seen=dirty_.exchange(false,std::memory_order_acq_rel);
        return drain() || seen;
    }
    void run() noexcept {
        pthread_setname_np("x64arm.socket.idle");
        (void)pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE,0);
        std::array<struct kevent,16> events{};
        std::unique_lock lock(mutex_);
        for(;;){
            start_.wait(lock,[&]{return armed_;});
            waiting_=true;lock.unlock();
            const int count=::kevent(queue_,nullptr,0,events.data(),static_cast<int>(events.size()),nullptr);
            const int error=count<0?errno:0;
            bool real=false;
            for(int i=0;i<count;++i)if(events[static_cast<std::size_t>(i)].filter!=EVFILT_USER)real=true;
            // 取走的 socket 事件不會再出現在 kqueue：不論是否仍在武裝都記下來，協調者下一輪據此完整輪詢。
            if(real)dirty_.store(true,std::memory_order_release);
            lock.lock();waiting_=false;
            const bool notify=real && armed_;
            std::function<void()> local;
            if(notify)local.swap(local_);
            if(notify || (count<0 && error!=EINTR))armed_=false;
            lock.unlock();idle_.notify_all();
            if(notify){
                fired_.fetch_add(1,std::memory_order_relaxed);
                if(local)local();
                else{
                    notified_.fetch_add(1,std::memory_order_relaxed);quiet_since_.store(now_ns(),std::memory_order_relaxed);
                    wake_->notify();
                }
            }
            local=nullptr;
            lock.lock();
        }
    }
    std::shared_ptr<SharedWake> wake_;int queue_{-1};
    std::mutex mutex_;std::condition_variable start_,idle_;
    bool armed_{},waiting_{};std::function<void()> local_; // 由 mutex_ 保護
    std::atomic<bool> dirty_{false}; // 監看執行緒取走了協調者尚未得知的 socket 事件
    // 以下只由協調者讀寫。
    std::vector<Key> registered_;bool valid_{},quiet_{},awaiting_quiet_{};
    std::uint64_t quiet_activity_{};std::int64_t quiet_begin_{},quiet_review_{},backoff_{},prepare_after_{};
    std::atomic<std::int64_t> quiet_since_{0};
    static inline std::atomic<SocketIdleWatch*> instance_{nullptr};
    static inline std::atomic<std::uint64_t> prepared_{},skipped_{},changes_{},fired_{},notified_{},deferred_{};
};
}
#endif
