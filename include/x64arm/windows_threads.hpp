#pragma once
#include "x64arm/windows_runtime.hpp"
#include "x64arm/windows_exceptions.hpp"
#include "x64arm/host_instruction_budget.hpp"
#include <algorithm>
#include <atomic>
namespace x64arm {
struct MultimediaThreadTask {
    std::uint64_t handle{};
    int base{},minimum{},maximum{},relative{};
    bool operator==(const MultimediaThreadTask&) const = default;
};
enum class ThreadStatus { Runnable, Waiting, Exited };
// 執行緒表與狀態仍由原有鎖保護。只在喚醒時讓先前略過等待者的索引失效。
// 新增、刪除與換表由執行緒身分索引處理。共用同一宿主程序的其他執行個體
// 最多使下一次查詢重建，不會共用執行緒節點。
class GuestThreadStatus {
    ThreadStatus value_{ThreadStatus::Runnable};
    static inline std::atomic<std::uint64_t> wake_epoch_{1};
public:
    GuestThreadStatus()=default;
    GuestThreadStatus(const GuestThreadStatus&)=default;
    GuestThreadStatus& operator=(const GuestThreadStatus& other) noexcept {return *this=other.value_;}
    GuestThreadStatus& operator=(ThreadStatus next) noexcept {
        const bool waking=next==ThreadStatus::Runnable && value_!=next;
        value_=next;
        if(waking)wake_epoch_.fetch_add(1,std::memory_order_release);
        return *this;
    }
    operator ThreadStatus() const noexcept {return value_;}
    explicit operator int() const noexcept {return static_cast<int>(value_);}
    static std::uint64_t wake_epoch() noexcept {return wake_epoch_.load(std::memory_order_acquire);}
};
enum class ThreadWaitKind { HeapRetry, Http, Resolver, SocketSelect, Objects, Sleep, Critical, CriticalRetry, Completion, CrtLock, StandardInput, ConsoleInput, GuiSend, GuiInput, Slim, Condition, Once, LoaderRetry, ProcessInputIdle, FileIo, RegisteredWait, RegisteredWaitCompletion, TimerQueueCompletion, RegistryNotify, ThreadpoolCompletion, PowerNotificationCompletion, EtwTrace, EtwEnable, DebugEvent, MediaFoundation, ServiceControl, CrtFileRetry, CrtProcess, CrtLockRetry, NativeDevice, Perflib, HandleTransfer, ProcessCreation, RemoteThreadCreation, RegistryIo, Address, PresentRetry, ShaderRetry, ThreadOrdering, OpenGlSync, RemoteSnapshot };
struct ThreadWait {
    ThreadWaitKind kind{ThreadWaitKind::Objects};
    std::vector<std::uint64_t> handles;
    std::vector<std::uint32_t> socket_events;
    std::uint64_t deadline{UINT64_MAX};
    bool all{}, alertable{};
    bool shared{}, critical{}, signaled{}, timed_out{};
    bool slim_timed{}; // 共用 SRW 等待的限時介面：取得回 true，逾時回 false。
    bool null_wait{}; // 對 NULL handle 自旋等待的短暫停駐（Sleep 類）：完成時回 WAIT_FAILED，LastError 已在停駐前寫成 ERROR_INVALID_HANDLE。
    bool native_alert{}; // NT 原生可警示等待（NtWaitFor*／NtSignalAndWaitForSingleObject／NtDelayExecution 承接）：物件未滿足時 NtAlertThread 的警示以 STATUS_ALERTED 結束。
    std::uint64_t order{}; // 等待的進入序號：物件、SRW、臨界區段、CRT 鎖、條件變數與位址等待依先進先出交付。
    std::uint64_t gui_window{},gui_drag_detection{},gui_move_size{};
    std::uint32_t gui_min{},gui_max{},gui_mask{UINT32_MAX};bool gui_new_only{},gui_callbacks{true};
    bool operator==(const ThreadWait&) const = default;
};
struct ThreadStackGuard {
    std::uint32_t guarantee{};
    bool armed{},overflow{};
    std::uint64_t limit(std::uint64_t base)const{return armed?base+guarantee+4096:base;}
    bool operator==(const ThreadStackGuard&) const = default;
};
struct GuestThreadBootstrap {
    std::optional<GuestState> context;
    std::uint64_t stack_low{},stack_high{},stack_allocation{};
    std::vector<std::uint8_t> security_descriptor;
    std::uint32_t access{0x1fffffU};
    bool inherit{},hidden_from_debugger{},skip_thread_attach{},bypass_process_freeze{};
};
// 所有輸出均位於呼叫程序；入口、參數及外部堆疊則屬於目標程序。
struct RemoteThreadOutputs {
    struct Attribute {std::uint64_t kind,address,returned;};
    std::uint64_t handle{},client{},identifier{};
    std::vector<Attribute> attributes;
    unsigned arguments{};
    bool native{},suspended{},default_stack{};
    // boolean：Win32 BOOL 結果（成功時關閉執行緒控制代碼，DebugBreakProcess）；break_in：入口改用目標程序的 ntdll!DbgUiRemoteBreakin。
    bool boolean{},break_in{};
};
struct GuestThread {
    struct SystemCallFrame {
        std::uint64_t stack{},caller{},resume{},flags{};
        std::uint64_t expected_stack{},resume_stack{},resume_rcx{},resume_rdx{},resume_r11{};
        std::vector<std::uint8_t> saved_memory;
        // 只有被診斷篩選器選中的呼叫才記錄返回；巢狀呼叫各自保留身分。
        std::uint32_t traced_call{UINT32_MAX};
        std::uint32_t call_id{UINT32_MAX};
        // 進入核心時的啟用狀態：首次註冊不回呼，清除後也不回呼。
        bool instrumented{};
        // Win32 包裝尾呼叫被改寫的 ntdll 入口（不是核心轉換）：返回時把 NTSTATUS 轉成 BOOL 並設定 LastError，
        // 只由協調者的 finish_system_call 收尾（worker 摺疊不處理）。見 tail_call_native_bool。成功時 LastError 還原成呼叫前的 win32_error。
        bool win32_bool{};
        std::uint32_t win32_error{};
        bool operator==(const SystemCallFrame&) const = default;
    };
    GuestState context;
    std::vector<SystemCallFrame> system_calls;
    std::vector<CallbackFrame> callbacks;
    std::vector<GuestCallback> apcs;
    std::vector<std::uint64_t> console_handlers; // 控制事件接收時的 handler 快照。
    std::vector<SortState> sorts;
    std::vector<ExceptionDispatch> exceptions;
    std::array<std::uint64_t,128> fls_values{};
    std::array<std::uint64_t,1088> tls_values{};
    std::uint64_t teb{}, exception_area{}, stack_base{}, stack_size{}, errno_cell{}, entry{};
    ThreadStackGuard stack_guard;
    bool owns_stack{true},skip_thread_attach{};
    bool loader_attached{}; // 已進入載入器的執行緒初始化；靜態 TLS 位址可能已交給模組保存。
    bool async_shell_registration{};
    std::uint32_t strong_name_error{}; // CLR 強式名稱作業的 HRESULT，與 Win32 LastError 各自保存。
    std::uint64_t static_tls_base{},static_tls_size{};
    std::uint64_t fiber{},fiber_stack_allocation{},desktop_handle{};
    std::uint64_t msvc_exception_cells{},msvc_exception_area{};
    std::uint64_t impersonation_token{};
    std::vector<std::uint8_t> security_descriptor;
    std::uint32_t pseudo_access{0x1fffffU};
    std::uint32_t public_id{}; // Windows 對外身分；排程、IPC 與 CPU context 仍使用本機索引。
    std::uint64_t cycles{}; // 客體執行成本；等待不累計，與宿主牆鐘獨立。
    std::array<std::uint8_t,16> activity_id{};
    std::uint64_t affinity{UINT64_MAX}, strtok_cursor{}, wcstok_cursor{}, mbstok_cursor{}, invalid_parameter_handler{}, crt_signal_cells{};
    // SetThreadLocale／SetThreadUILanguage／SetThreadPreferredUILanguages；0 與空清單表示沿用使用者預設。
    std::uint32_t locale{}, ui_language{};
    std::vector<std::u16string> preferred_ui_languages;
    // RtlSetThreadPlaceholderCompatibilityMode；0（PHCM_APPLICATION_DEFAULT）表示沿用程序設定。
    std::int8_t placeholder_mode{};
    std::uint32_t com_process_token{};
    std::uint32_t avi_initializations{};
    std::uint64_t com_call_context{}; // CoSwitchCallContext 設定的呼叫內容物件（不持有參照，與 Windows 相同）。
    std::uint32_t com_cancel_enabled{}; // CoEnableCallCancellation 的巢狀次數。
    std::uint32_t suspended{}, exit_code{}, ideal_processor{};
    std::int32_t priority{};
    MultimediaThreadTask multimedia;
    unsigned work_deadline_boost{}; // 僅在派送有期限的工作時套用，不更改客體設定的執行緒優先序。
    // 先估算成功喚醒後的優先序，直到重新取得鎖才實際套用。
    std::uint32_t boost_after_wake(bool process_disabled) const {
        return !process_disabled && !priority_boost_disabled && priority > -15 && priority < 15
            ? 1U : dynamic_priority_boost;
    }
    int effective_priority(std::uint32_t process_class,bool background) const {
        return effective_priority(process_class,background,dynamic_priority_boost);
    }
    int effective_priority(std::uint32_t process_class,bool background,std::uint32_t boost) const {
        return std::max(inherited_priority,own_priority(process_class,background,boost));
    }
    // 優先權繼承：持有臨界區段或 SRW 獨占鎖時，等待者中的最高有效優先權；0 表示沒有。等待者交付或離開後由協調者收回。
    int inherited_priority{};
    int own_priority(std::uint32_t process_class,bool background,std::uint32_t boost) const {
        if(multimedia.handle)return std::clamp(multimedia.base+multimedia.relative+static_cast<int>(work_deadline_boost),multimedia.minimum,multimedia.maximum);
        const int base=background || process_class==0x40?4:process_class==0x4000?6:process_class==0x8000?10:process_class==0x80?13:8;
        const int normal=priority==-15?1:priority==15?15:std::clamp(base+priority+static_cast<int>(boost),1,15);
        return std::min(15,normal+static_cast<int>(work_deadline_boost));
    }
    // 等待剛完成而尚未 dispatch；與 Windows 可停用的動態優先序提升分開。
    bool wake_pending{};
    // 最近一次由等待解析喚醒時的等待種類（schedule 依此分辨計時醒來與物件交接，見 X64ARM_RESIDENT_KEEP_CURRENT）。
    ThreadWaitKind wake_kind{};
    // 不交接（SRW／臨界區段 retry）喚醒時要重新取得的鎖位址：wake_pending 期間（被喚醒、尚未上 vCPU）同一把鎖不再喚醒下一位，見 resolve_thread_waits。
    std::uint64_t retry_lock{};
    // slot 0 停駐等待被撤銷、回到 API 入口重新執行時保留原排隊位置（只在同一呼叫點、同一堆疊沿用一次）。
    struct RevokedWait {std::uint64_t order{},rip{},rsp{};bool operator==(const RevokedWait&) const = default;} revoked_wait{};
    std::uint64_t last_dispatch_ticks{}; // 上次被排程執行的單調時鐘（100 ns），防餓死提升用。
    // 常駐平行 worker slot 的時間片期限（單調時鐘 100 ns）：期限內重新選取客體時保留原 slot，避免每次集合都輪替。
    std::uint64_t parallel_slice_deadline{};
    std::uint32_t completion_poll_streak{}; // 連續以逾時 0 查到空完成埠的次數；進入等待或取到封包時歸零。
    std::uint64_t null_wait_ticks{}; // 上次對 NULL handle 等待的單調時鐘（100 ns），判定是否在自旋。
    // 上次 SetEvent／ReleaseSemaphore 成功（交出工作）的單調時鐘（100 ns）：寬限內不當單槽搶占的受害者、重選時先保住 slot（見 resident_preempt_plan）。
    std::uint64_t wake_grant_ticks{};
    // 仍可執行卻失去 vCPU（單槽搶占受害、重選落選）的單調時鐘（100 ns）；晚於 last_dispatch_ticks 才有效，重新上 vCPU 即失效。
    std::uint64_t slot_lost_ticks{};
    // 非同步 I/O 送出時仍在等 vCPU 而須優先返回的單調時鐘（100 ns，見 prefer_interrupted）；同樣晚於 last_dispatch_ticks 才有效。
    std::uint64_t io_return_ticks{};
    // 優先返回後保住 vCPU 的期限（單調時鐘 100 ns）：期限內不當搶占受害者，重選時排在最前。
    std::uint64_t slot_hold_until{};
    // 這一段「停在函式尾端而延後換下」的起點，以及已用額度全部補回的時刻（單調時鐘 100 ns），用來限制長度與次數。
    std::uint64_t tail_hold_ticks{},tail_hold_due{};
    bool interrupted() const {return slot_lost_ticks>last_dispatch_ticks;}
    bool io_return() const {return io_return_ticks>last_dispatch_ticks;}
    void lose_slot(std::uint64_t now) {if(status==ThreadStatus::Runnable && !interrupted())slot_lost_ticks=now;}
    std::uint64_t sleep_zero_ticks{}; // 上次 Sleep(0) 的單調時鐘（100 ns）與連續次數，判定是否與其他執行緒互相讓出（見 resident_block_service_impl）。
    std::uint32_t sleep_zero_streak{};
    std::uint32_t dynamic_priority_boost{};
    bool priority_boost_disabled{};
    std::uint32_t power_control{}, power_state{};
    bool dynamic_code_opt_out{};
    bool hidden_from_debugger{},bypass_process_freeze{};
    std::uint32_t last_native_status{};
    std::optional<std::uint32_t> error_mode; // 未覆寫時沿用程序錯誤模式。
    std::u16string description;
    std::int32_t cursor_show_delta{};
    struct KeyboardQueue {
        std::uint64_t cursor{0xd000+32512};
        std::int32_t cursor_count{};
        std::array<std::uint8_t,256> keys{},last_physical{};
        bool operator==(const KeyboardQueue&) const=default;
    } keyboard_queue;
    std::uint64_t keyboard_queue_owner{};
    std::uint64_t gui_pump_time{},dpi_context{};
    std::uint64_t message_extra{};std::uint32_t message_time{},message_position{};
    std::uint8_t message_source_device{},message_source_origin{}; // 最近取出訊息的 INPUT_MESSAGE_SOURCE。
    bool terminating{},forced_stop{};
    // _beginthread 傳回的 handle：常式返回時結束碼為 0，執行緒結束時由 CRT 自動關閉。
    std::uint64_t crt_detached_handle{};
    std::uint64_t crt_entry_module{}; // UCRT 於執行緒存續期間持有進入點所在 DLL 的參照。
    GuestThreadStatus status;
    ThreadWait wait;
    bool registry_turn{},registry_yielded{}; // 曾因登錄交易延後、醒來後優先開始一次；已為此讓出過一次。
    std::optional<ThreadWait> registry_deferred_wait; // I/O 門閂不消耗已喚醒入口的原等待結果。
    bool operator==(const GuestThread&) const = default;
};
struct GuestFiber {
    GuestState context;
    std::vector<CallbackFrame> callbacks;
    std::vector<SortState> sorts;
    std::vector<ExceptionDispatch> exceptions;
    std::array<std::uint64_t,128> fls_values{};
    std::uint64_t stack_base{},stack_size{},stack_allocation{},exception_list{UINT32_MAX},active_thread{},last_thread{};
    ThreadStackGuard stack_guard;
    std::uint64_t msvc_exception_cells{},msvc_exception_area{};
    // 由執行緒轉換而來的 fiber 持有該執行緒的堆疊保留區：執行緒可能在別的 fiber 上結束，原堆疊要到刪除這個 fiber 才釋放。
    bool float_switch{},deleting{},owns_thread_stack{};
    bool operator==(const GuestFiber&) const = default;
};
struct ThreadRuntime {
    bool context_saved{};
    std::vector<std::uint64_t> retained_wait_handles; // 已關閉客體 handle 的既有等待仍持有核心物件。
    std::map<std::uint64_t,GuestThread> items;
    std::map<std::uint64_t,GuestFiber> fibers;
    std::map<std::u16string,std::uint32_t> multimedia_task_indices;
    std::uint64_t current{1}, next_id{2}, remaining{4096};
    template<class Self> static auto& input_queue(Self& self,std::uint64_t id){
        auto& thread=self.items.at(id);
        return thread.keyboard_queue_owner?self.items.at(thread.keyboard_queue_owner).keyboard_queue:thread.keyboard_queue;
    }
    auto& input_queue(std::uint64_t id){return input_queue(*this,id);}
    const auto& input_queue(std::uint64_t id) const{return input_queue(*this,id);}
    std::uint64_t slice_deadline{UINT64_MAX}; // 宿主時鐘模式的時間片上限，單位 100 ns。
    std::uint64_t preempt_not_before{}; // 剛釋放互斥鎖：這個時間點（100 ns）前的服務邊界不換人，見 ReleaseMutex。
    HostInstructionBudget host_instruction_budget;
    bool yield{};
    bool prefer_awakened{}; // 這次讓出是為了被喚醒者：同優先序時也選它，不走一般輪替。
    // 常駐中斷返回的排程：完整輪詢外部事件與逾時，但時間片未到期時續跑目前執行緒，不強制輪替。
    bool interrupt_poll{};
    bool operator==(const ThreadRuntime&) const = default;
};
}
