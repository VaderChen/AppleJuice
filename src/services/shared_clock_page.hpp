#pragma once
#include "x64arm/host_yield.hpp"
#include "kernel_clock_layout.h"
#include "monotonic_clock.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string_view>
#include <system_error>
#include <thread>
#if defined(__APPLE__)
#include <pthread.h>
#include <time.h>
#endif

namespace x64arm::detail {
// KUSER_SHARED_DATA 的時間欄位（InterruptTime、SystemTime、TickCount）。Windows 由時脈中斷更新，與程序有沒有呼叫系統服務無關；
// 本引擎由協調者在每次同步時鐘時改寫。客體若只讀這一頁等時間前進而不呼叫任何函式，協調者沒有機會執行，時間就停住。
// 這條宿主執行緒只在「程序正在運算，而這頁超過一刻（15.625 ms）沒有更新」時依最後一次快照推算並補寫；
// 協調者持續更新時每 62.5 ms 核對一次，程序閒置時每 250 ms 一次。X64ARM_SHARED_CLOCK_TICKER=0 關閉。
class SharedClockPage {
public:
    explicit SharedClockPage(std::uint8_t* page):state_(std::make_shared<State>()){
        state_->page=page;
        static const bool enabled=[] {const auto* value=std::getenv("X64ARM_SHARED_CLOCK_TICKER");return !value || std::string_view(value)!="0";}();
        if(enabled)try{std::thread([state=state_]{run(*state);}).detach();}catch(const std::system_error&){}
    }
    ~SharedClockPage(){
        {const Hold hold(state_->busy);state_->page=nullptr;}
        {const std::lock_guard lock(state_->mutex);state_->stopping=true;}
        state_->changed.notify_one();
    }
    SharedClockPage(const SharedClockPage&)=delete;
    SharedClockPage& operator=(const SharedClockPage&)=delete;
    // 協調者改寫時間欄位期間持有；兩邊依序寫入，讀者看到的時間不會倒退。
    class Hold {
        std::atomic<bool>& busy_;
    public:
        explicit Hold(std::atomic<bool>& busy) noexcept:busy_(busy){
            for(unsigned round=0;busy_.exchange(true,std::memory_order_acquire);++round)if(round>=64)host_yield();
        }
        ~Hold(){busy_.store(false,std::memory_order_release);}
        Hold(const Hold&)=delete;Hold& operator=(const Hold&)=delete;
    };
    std::atomic<bool>& busy() noexcept {return state_->busy;}
    // 持有 Hold 時記下協調者的快照；宿主執行緒在協調者讀完時鐘後才補寫過較新的值時傳回 false，這次不改寫時間欄位。
    [[nodiscard]] bool record(std::uint64_t host,std::uint64_t monotonic,std::uint64_t filetime) noexcept {
        if(host<state_->written)return false;
        state_->host=host;state_->monotonic=monotonic;state_->filetime=filetime;return true;
    }
private:
    static constexpr std::uint64_t tick=X64ARM_KERNEL_TICK_INCREMENT; // 15.625 ms（100 ns 單位）
    struct State {
        std::atomic<bool> busy{};std::uint8_t* page{};
        std::uint64_t host{},monotonic{},filetime{},written{};
        std::mutex mutex;std::condition_variable changed;bool stopping{};
    };
    static std::uint64_t process_cpu_ticks() noexcept {
#if defined(__APPLE__)
        return clock_gettime_nsec_np(CLOCK_PROCESS_CPUTIME_ID)/100;
#else
        return 0;
#endif
    }
    // KSYSTEM_TIME：LowPart 與 High1Time 一次寫入，x64 讀者以單次 8 位元組載入取得一致的值。
    static void store_time(std::uint8_t* at,std::uint64_t value) noexcept {
        const auto high=static_cast<std::uint32_t>(value>>32);
        std::memcpy(at+8,&high,4);std::memcpy(at,&value,8);
    }
    // 補寫一次；協調者剛更新過就不動。傳回這頁先前是否已過期。
    static bool refresh(State& s) noexcept {
        const Hold hold(s.busy);
        const auto now=monotonic_ticks();
        if(!s.page || !s.host || now<=s.host || now-s.host<tick)return false;
        s.written=now;const auto elapsed=now-s.host,monotonic=s.monotonic+elapsed,filetime=s.filetime+elapsed;
        store_time(s.page+0x008,monotonic);store_time(s.page+0x014,filetime);
        const auto count=monotonic/tick;store_time(s.page+0x320,count);
        const auto low=static_cast<std::uint32_t>(count);std::memcpy(s.page,&low,4);
        return true;
    }
    static void run(State& s) noexcept {
#if defined(__APPLE__)
        pthread_setname_np("x64arm.clock");
        (void)pthread_set_qos_class_self_np(QOS_CLASS_USER_INITIATED,0);
#endif
        auto interval=4*tick;unsigned quiet=0;
        auto before=monotonic_ticks(),cpu=process_cpu_ticks();
        for(;;){
            {
                std::unique_lock lock(s.mutex);
                if(s.changed.wait_for(lock,std::chrono::nanoseconds(interval*100),[&]{return s.stopping;}))return;
            }
            const auto now=monotonic_ticks(),used=process_cpu_ticks();
            const bool computing=(used-cpu)*8>=now-before;before=now;cpu=used;
            // 宿主滿載時運算中的執行緒可能一整刻都沒分到核心：補寫期間連續四次沒有運算才視為閒置。
            quiet=computing?0:quiet+1;
            const bool stale=(computing || (interval==tick && quiet<4)) && refresh(s);
            interval=stale?tick:quiet?16*tick:4*tick;
        }
    }
    std::shared_ptr<State> state_;
};
}
