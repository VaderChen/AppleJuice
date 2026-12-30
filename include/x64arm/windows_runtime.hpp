#pragma once
#include "x64arm/windows_com_marshal.hpp"
#include "x64arm/windows_com_agile.hpp"
#include "x64arm/process_io.hpp"
#include "x64arm/certificates.hpp"
#include "x64arm/http.hpp"
#include "x64arm/host_services.hpp"
#include "x64arm/eventlog.hpp"
#include "x64arm/etw_state.hpp"
#include "x64arm/crypto.hpp"
#include "x64arm/ncrypt.hpp"
#include "x64arm/wintrust.hpp"
#include "x64arm/network.hpp"
#include "x64arm/tls.hpp"
#include "x64arm/registry.hpp"
#include "x64arm/state.hpp"
#include "x64arm/readonly_files.hpp"
#include "x64arm/file_position.hpp"
#include "x64arm/shared_event.hpp"
#include "x64arm/object_directory.hpp"
#include "x64arm/machine_clock.hpp"
#include "x64arm/windows_tokens.hpp"
#include "x64arm/windows_lsa.hpp"
#include "x64arm/windows_com_context.hpp"
#include "x64arm/windows_com_bind.hpp"
#include "x64arm/windows_com_rot.hpp"
#include "x64arm/com_error.hpp"
#include "x64arm/windows_com_error.hpp"
#include "x64arm/windows_type_library.hpp"
#include "x64arm/guest_callback.hpp"
#include "x64arm/windows_com_proxy.hpp"
#include "x64arm/diagnostic_events.hpp"
#include <chrono>
#include <unordered_map>
#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <deque>
#include <memory>
#include <new>
#include <vector>
#include <string>

namespace x64arm {
struct RuntimeFunction {
    std::uint32_t begin{}, end{}, unwind{};
    bool operator==(const RuntimeFunction&) const = default;
};
namespace detail {
// 大型 PE 索引需要獨佔宿主頁才能與已驗證的唯讀快照共用實體頁。
// 不改動一般配置器管理的頁面。小型及動態表沿用原配置器。
inline constexpr std::size_t pe_shared_page_minimum=4U*1024U*1024U;
#if defined(__APPLE__) && defined(__aarch64__)
void* allocate_pe_table_pages(std::size_t);
void release_pe_table_pages(void*,std::size_t) noexcept;
template<class T> struct PeTableAllocator {
    using value_type=T;
    PeTableAllocator()=default;
    template<class U> PeTableAllocator(const PeTableAllocator<U>&) noexcept {}
    template<class U> bool operator==(const PeTableAllocator<U>&) const noexcept {return true;}
    [[nodiscard]] T* allocate(std::size_t n) {
        if(n>SIZE_MAX/sizeof(T))throw std::bad_array_new_length();
        if(alignof(T)<=4096 && n*sizeof(T)>=pe_shared_page_minimum)
            return static_cast<T*>(allocate_pe_table_pages(n*sizeof(T)));
        return std::allocator<T>{}.allocate(n);
    }
    void deallocate(T* p,std::size_t n) noexcept {
        if(alignof(T)<=4096 && n*sizeof(T)>=pe_shared_page_minimum)
            release_pe_table_pages(p,n*sizeof(T));
        else std::allocator<T>{}.deallocate(p,n);
    }
};
using RuntimeFunctions=std::vector<RuntimeFunction,PeTableAllocator<RuntimeFunction>>;
#else
using RuntimeFunctions=std::vector<RuntimeFunction>;
#endif
}
struct RuntimeImage {
    std::uint64_t base{}, size{}, stack_base{}, stack_size{};
    std::uint32_t provider_data_rva{},provider_data_size{},provider_data_used{};
    // COM 方法的公開入口（見 builtin_module_data.hpp）：程式碼與目標資料槽的 RVA、總數與已發布數量。
    std::uint32_t method_code_rva{},method_cells_rva{},method_slots{},method_slots_used{};
    std::uint64_t tls_index{};
    std::vector<std::uint8_t> tls_data;
    std::size_t tls_zero{}, tls_alignment{16};
    std::uint64_t function_table{};
    std::vector<std::uint64_t> tls_callbacks;
    detail::RuntimeFunctions functions;
    // RtlAddFunctionTable 登錄的表不要求排序（Windows 標為 RF_UNSORTED）：未排序或範圍重疊時保留原順序，查詢改用線性搜尋。
    bool unsorted_functions{};
    std::map<std::string, std::uint32_t> export_names;
    std::map<std::uint32_t, std::uint32_t> export_ordinals;
    std::u16string path;
    // 內部產碼保留函式表供執行／unwind 使用，但不是載入器 DLL 或檔案映像。
    bool private_code{};
    std::map<std::uint32_t, std::string> export_forwarders;
    std::uint64_t entry{};
    bool large_address_aware{true};
    bool guard_cf{}, guard_long_jump{};
    std::uint64_t guard_check_cell{}, guard_dispatch_cell{};
    std::uint64_t guard_xfg_check_cell{},guard_xfg_dispatch_cell{},guard_xfg_table_dispatch_cell{};
    std::vector<std::uint32_t> guard_targets, guard_long_jump_targets;
    bool operator==(const RuntimeImage&) const = default;
};
struct RuntimeFunctionTable {
    RuntimeImage image;
    std::uint64_t range_end{};
    std::uint32_t count{};
    std::uint32_t capacity{};
    std::uint64_t handle{};
    std::uint64_t identifier{},callback{},context{};
    std::u16string out_of_process_callback;
    bool operator==(const RuntimeFunctionTable&) const = default;
};
enum class MsvcExceptionKind : unsigned { BadCast,BadTypeid,NonRtti,Exception,BadAlloc,BadFunction,LogicError,LengthError,OutOfRange,RuntimeError,RegexError,InvalidArgument,OverflowError,SystemError,IosFailure,BadException,FutureError,ImproperLock,ImproperSchedulerAttach,ImproperSchedulerDetach,InvalidMultipleScheduling,InvalidSchedulerPolicyKey,InvalidSchedulerPolicyThreadSpecification,InvalidSchedulerPolicyValue,MissingWait,SchedulerResourceAllocationError,LegacyBadCast,LegacyBadTypeid,LegacyNonRtti,LegacyException,BadAlloc60,BadException60,BadCast60,BadTypeid60,NonRtti60,LogicError60,RuntimeError60,DomainError60,LengthError60,OutOfRange60,OverflowError60,RangeError60,UnderflowError60,Count };
struct RuntimeCxxExceptions {
    RuntimeImage image;
    std::uint64_t vc6_string_what{};
    std::array<std::uint64_t,static_cast<unsigned>(MsvcExceptionKind::Count)> throw_info{},vtable{},message{};
    bool operator==(const RuntimeCxxExceptions&) const = default;
};
struct Eh4Operation {
    enum class Phase { Cookies, Filter, GlobalUnwind, Finally } phase{Phase::Cookies};
    enum class AfterCookies { Walk, Return, Transfer } after_cookies{AfterCookies::Walk};
    GuestState entry;
    std::uint32_t cookie{}, checker{}, record{}, frame{}, context{}, dispatcher{}, scope{}, ebp{}, handler{};
    std::uint64_t pointers{};
    std::int32_t level{-2}, parent{-2}, target{-2};
    // EH3 沒有 cookie header，scope 鏈以 -1 結束；EH4 使用 16-byte header 與 -2。
    std::int32_t root_level{-2};unsigned scope_header{16},scope_count{4096};
    unsigned arguments{6};
    std::uint32_t disposition{1};
    std::size_t exception_depth{}, callback_depth{};
    unsigned steps{};
    bool unwinding{}, called{},legacy3{},local_only{},cxx_unwind{},callee_cleanup{};
    bool operator==(const Eh4Operation&) const = default;
};
struct CrtJumpOperation {
    GuestState restored;std::uint64_t buffer{};
    std::uint32_t registration{UINT32_MAX};
    bool operator==(const CrtJumpOperation&) const = default;
};
struct RuntimeModule {
    RuntimeImage image;
#ifdef X64ARM_HOST_SERVICES_TRANSLATION_IMAGE
    std::optional<TranslationImage> translation{};
#endif
    std::string name;
    std::set<std::uint64_t> dependencies;
    std::vector<std::pair<std::uint64_t,std::size_t>> mappings;
    std::uint32_t references{}, tls_slot{UINT32_MAX};
    bool loading{}, attached{}, pinned{}, no_thread_calls{}, notification_ready{}, synthetic{};
    bool operator==(const RuntimeModule&) const = default;
};
struct ModuleStep {
    GuestCallback callback;
    std::uint64_t module{};
    bool check_result{}, complete{}, unmap{};
    bool operator==(const ModuleStep&) const = default;
};
struct DllNotificationRegistration {
    std::uint64_t function{}, context{};
    bool operator==(const DllNotificationRegistration&) const = default;
};
struct ModuleOperation {
    std::vector<ModuleStep> steps;
    std::vector<std::uint64_t> created;
    std::size_t index{};
    std::uint64_t result{};
    std::uint32_t error{};
    bool startup{}, unloading{}, rollback{}, exit_thread{};
    std::uint32_t thread_exit_code{};
    bool operator==(const ModuleOperation&) const = default;
};
enum class Continuation { NativeApc, NativeApcIoError, RecentDocument, GuiClipboardNotification, GuiBeginPaint, SocketAccept, ComAgileOperation, FunctionTableLookup, ExceptionFunctionLookup, CapturePreviousContext, GuiOpenIcon, ComBindOperation, D3DXProgressOperation, D3DCompileOperation, Msvcp100Operation, UnwindConsolidate, CrtAssertion, CrtFatalDialog, GuiMouseInput, GuiMoveSize, ThemeTextOperation, MdiMoveOperation, StorageOperation, StorageCopyOperation, GuiGrayString, ComOperation, AutomationOperation, DirectInputEnumeration, StackWalkOperation, DemangleOperation, Eh4Operation, GuiAsyncSend, GuiAsyncCallback, GuiWaitMessage, DWriteOperation, CrtNewResult, CrtNewRetry, CrtInvalidNewMode, GuiSendTimeout, AccessibleOperation, SafeArrayOperation, OleStreamCopy, PrintAbort, UnhandledFilter, FiberDelete, UserApc, GuiIntegerText, WindowEnumeration, LocaleEnumeration, RegistryBooleanResult, ResourceEnumeration, MetafileEnumeration, GuiWinEvent, FileTransfer, ReturnUntilFalse, Return, Startup, InitTermE, Exit, ThreadExit, ReturnCallback, Exception, ContinueException, SehFilter, GuiNcCreate, GuiCreate, GuiCreateShow, GuiDialogInit, GuiModalInit, GuiModalDispatch, GuiModalEnd, GuiDestroy, GuiDestroyDefault, GuiMenuInit, GuiMenuFinish, GuiSentMessage, GuiControlOperation, CrtExit, Sort, OleVariantClear, OleVariantCopy, ModuleOperation, OleReleaseStgMedium, MsvcCopy, MsvcUnwind, MsvcCatch, MsvcDestroy, GuiWindowPos, GuiWindowNcCalc, GuiHook, GuiMsgFilterSystem, GuiModalSystemFilter, GuiModalFilter, GuiCbtCreate, GuiCreationNcCreate, GuiCreationNcCalc, GuiCreationCreate, GuiCreationFinish, GuiCreationAbort, GuiDialogProc, GuiBusyHook, GuiBusyResult, OleClipboardOperation, GuiPropertySheet, GuiCbtAction, FontEnumeration, OnExitTable, InitOnce, RegisteredWait, ReturnCallbackFreeHeap, NtCloseResult, ReturnZeroFreeHeap, CertificateDecodeAllocation, CertificateFind, SymbolFunctionEntry, MiniDumpOperation, EtwCallback, EtwProcess, WinrtOperation, NativeV8Operation, NativeOperation, TypeLibraryInvoke, TypeLibraryAddress, PrintDialogOperation, PageSetupStart, PageSetupResult, PageSetupHook, PageSetupPaint, PrintPropertyPageOperation, ShellItemOperation, ComMarshalOperation, OleDragLoop, OleDragTarget, ComProxyDispatch, ComErrorSet, ComErrorRetire, RestrictedError, WinrtOriginSetup, WinrtOriginFinish, GuiDragDetection, ComContextOperation, MediaFoundationQuery, InitTerm, ReturnUntilFailure, ServiceMain, ServiceControl, GuiTextThunk, BeepTone, PolicyRetry, OlePersistence, CrtLongjmp, ComRotOperation, PerflibOperation, MciWait, ConsoleControl, TaskDialogOperation, DdeOperation, ComSpyOperation, GdiplusStream, FontPackage, WinUsbTransfer, WinUsbOverlapped, KernelRequest, SehFinally, MsiOperation, EsentOperation, NestedResult, MonitorEnumeration, GuiRetrievedMessage, AcmEnumeration, SymbolEnumeration, MsvcTranslate, SymbolEvent, SymbolEventRetry, GuiInputHook };
struct GuiHookFrame {
    std::vector<std::uint64_t> handles,scratch;
    std::size_t index{};
    Continuation continuation{Continuation::ReturnCallback};
    std::uint64_t value{},cbt_source{},cbt_marshaled{};std::int32_t type{};bool wide{true};
    bool operator==(const GuiHookFrame&) const = default;
};
inline constexpr bool native_apc_continuation(Continuation value){
    return value==Continuation::NativeApc || value==Continuation::NativeApcIoError;
}
struct CallbackFrame {
    GuestState saved;
    std::vector<GuestCallback> callbacks;
    std::size_t index{};
    Continuation continuation{Continuation::Return};
    std::uint64_t value{};
    std::size_t exception_depth{};
    bool loader_notification_lock{};
    GuiHookFrame hook{};
    std::vector<std::uint64_t> shell_deliveries{};
    std::uint32_t etw_seh_boundary{UINT32_MAX};
    std::uint32_t user_seh_boundary{UINT32_MAX};
    std::uint64_t initializer_next{}, initializer_end{};
    std::optional<GuestState> unwind_target{};
    std::uint64_t gui_erase_window{};
    std::optional<std::vector<std::array<std::int32_t,4>>> gui_erase_clip;
    bool gui_sent_message{}; // 同執行緒 SendMessage 進入的視窗程序：期間目前輸入來源為不可用。
    bool operator==(const CallbackFrame&) const = default;
};
struct CrtIoLock {
    std::uint64_t key{};bool lowio{};
    bool operator==(const CrtIoLock&)const=default;
};
struct CrtIoOperation {
    std::uint64_t id{},call{},stack{};
    std::vector<CrtIoLock> locks;
    bool operator==(const CrtIoOperation&)const=default;
};
struct CrtFile {
    std::vector<std::uint8_t> bytes{};
    std::uint64_t position{};
    bool eof{}, error{},lowio_eof{};
    std::shared_ptr<HostFile> native{};
    FileMetadata metadata{};
    std::string key{};
    bool readable{true}, writable{}, append{}, text{},commit_on_close{};
    std::string temporary_owner{}; // _rmtmp 只清除同一 CRT 所建立的暫存串流。
    std::uint32_t descriptor{}, sharing{7};
    std::uint64_t description{}, standard_handle{}, os_handle{};
    std::vector<std::uint8_t> pushback{};
    bool has_read{};
    struct Buffer {
        enum class Direction { None, Read, Write } direction{};
        std::uint32_t visible_end{}; // 傳統 getc 巨集可直接讀取的尾端，其後需要 CRT 文字轉換。
        std::uint64_t address{}, end{};
        std::uint32_t capacity{}, used{}, cursor{};
        bool owned{},configured{},unbuffered{};
        bool operator==(const Buffer&) const = default;
    } buffer{};
    std::uint64_t stream_address{};
    bool stdio{};
    std::uint32_t stdio_slot{UINT32_MAX};
    bool noinherit{},lowio_published{},lowio_handle_override{};
    std::uint64_t lowio_handle{};std::uint8_t lowio_flags{},lowio_read_flags{};
    std::uint32_t lowio_extended{4};
    std::uint64_t lowio_read_start{};
    bool lowio_utf8_translated{};
    std::uint8_t lowio_published_mode{};
    std::array<std::uint8_t,3> lowio_published_lookahead{10,10,10};
    std::array<std::uint8_t,3> lowio_lookahead{10,10,10};
    std::optional<char16_t> lowio_low_surrogate{};
    std::uint32_t lowio_error{};
    std::size_t lowio_needed_input{};
    std::array<std::uint8_t,8> lowio_multibyte{};
    std::uint8_t lowio_multibyte_size{};
    std::uint32_t lowio_multibyte_page{};
    std::uint8_t lowio_multibyte_maximum{};
    // filebuf 的單字元放回區只有內部碼元，保留最近一次解碼在外部檔案的位置與轉碼狀態。
    struct DecodedPosition {
        std::uint64_t buffer{},facet{},before{},after{};
        std::uint32_t initial_state{},final_state{};
        bool operator==(const DecodedPosition&) const = default;
    } decoded_position{};
    bool operator==(const CrtFile&) const = default;
};
struct MultimediaFile {
    std::shared_ptr<HostFile> native;
    std::string key;
    std::vector<std::uint8_t> bytes;
    std::uint64_t position{},size{},buffer{};
    std::uint32_t capacity{},growth{},mode{};
    std::uint64_t io_buffer{},io_offset{},io_next{};
    std::uint32_t io_capacity{},io_valid{},open_flags{};
    bool io_owned{},io_ready{};
    bool memory{};
    // 自訂 I/O 程序：客體 IOProc、其 FOURCC、交給程序的內部 MMIOINFO（開啟到關閉期間保留）與是否接受 Unicode 檔名。
    std::uint64_t procedure{},procedure_info{};std::uint32_t procedure_fourcc{};bool unicode_procedure{};
    bool operator==(const MultimediaFile&) const = default;
};
// mmioInstallIOProc 安裝的 I/O 程序（最近安裝者優先）。
struct MultimediaProcedure {std::uint32_t fourcc{};std::uint64_t procedure{};bool unicode{};bool operator==(const MultimediaProcedure&) const = default;};
struct WaitObject {
    enum class Kind { Event, Semaphore, Timer, Mutex, ChangeNotification, MemoryResource } kind{};
    std::uint32_t count{}, maximum{};
    bool manual_reset{};
    std::uint64_t due{}, period{},absolute_due{};
    std::uint64_t timer_owner{},timer_routine{},timer_argument{},timer_nominal_due{};
    std::uint32_t timer_tolerance{};
    std::u16string timer_reason;
    bool active{};
    bool display_event{};
    std::uint32_t memory_notification_type{};
    std::uint64_t mutex{}; // Mutex handle 指向獨立物件；同名建立的多 handle 共用 ownership。
    std::shared_ptr<SharedEvent> shared_event{};
    std::uint32_t access{0x1f0003};
    std::uint64_t identity{}; // Semaphore／Timer 的 handle 與狀態分開；複製 runtime 仍保留值語義。
    std::u16string name{};
    std::vector<std::uint8_t> security_descriptor{};
    // 資源條件由本輪同一份全系統 snapshot 更新；不把另一程序不同時間的半組
    // 低／高訊號混成可同時滿足的 WaitAll。shared event 僅提供傳輸生命週期與喚醒。
    bool signaled()const noexcept{return kind==Kind::MemoryResource?count!=0:shared_event?shared_event->signaled():count!=0;}
    std::uint32_t available_count()const noexcept{return shared_event?shared_event->count():count;}
    std::uint32_t release_semaphore(std::uint32_t increment,std::uint32_t* previous=nullptr,bool saturate=false){
        if(shared_event)return shared_event->release(increment,previous,saturate);
        if(!increment || increment>INT32_MAX)return 87;
        if(increment>maximum-count){if(!saturate)return 298;increment=maximum-count;}
        if(previous)*previous=count;count+=increment;return 0;
    }
    void set_signal(bool value){if(kind==Kind::MemoryResource)count=value?1U:0U;if(shared_event)shared_event->set(value);else count=value?1U:0U;}
    // 回傳是否取得：共用 event／號誌以原子操作取用，可能已被不持命名空間鎖的單一物件等待取走（見 SharedEvent::try_consume）。
    [[nodiscard]] bool consume_signal()noexcept{if(kind==Kind::MemoryResource)return true;if(shared_event)return shared_event->try_consume();if(!manual_reset && count)--count;return true;}
    bool operator==(const WaitObject&) const = default;
};
// 單一程序的 handle 上限：Windows 每個程序最多 2^24（16,777,216）個 handle。
inline constexpr std::size_t process_handle_limit=std::size_t{1}<<24;
// 檔案類 handle 表（WindowsServices::files_）是否還放得下 needed 個新項目，同樣以單一程序 handle 上限為界。
// 放不下時呼叫端回 ERROR_NOT_ENOUGH_MEMORY（8），與 wait 物件等其他 handle 表一致。
[[nodiscard]] constexpr bool file_table_has_room(std::size_t current,std::size_t needed=1) noexcept {return current<=process_handle_limit && needed<=process_handle_limit-current;}
static_assert(file_table_has_room(process_handle_limit-1) && !file_table_has_room(process_handle_limit) && file_table_has_room(process_handle_limit-2,2) && !file_table_has_room(process_handle_limit-1,2) && !file_table_has_room(process_handle_limit+1) && !file_table_has_room(0,process_handle_limit+1));
// wait 物件 handle 表：沿用 std::map 介面，另外維護計時器 handle 索引，以及指向同一物件（identity／mutex）的 handle 計數。
// 排程器每個時間片只需處理計時器；索引讓成本與計時器數量相關，而不是與全部 handle 數量相關。
// 計數讓關閉 handle 時判斷「是否為最後一個」不必掃過整個表（Forza Horizon 6 每秒約兩百次關閉，掃描期間持映射獨占鎖）。
// kind、identity、mutex 只在建立時設定（插入後不改變），因此由 emplace／erase 維護即可。
class WaitObjectTable {
public:
    using map_type=std::map<std::uint64_t,WaitObject>;
    using key_type=map_type::key_type;using mapped_type=map_type::mapped_type;using value_type=map_type::value_type;
    using size_type=map_type::size_type;using iterator=map_type::iterator;using const_iterator=map_type::const_iterator;
    iterator begin() noexcept {return items_.begin();}
    iterator end() noexcept {return items_.end();}
    const_iterator begin() const noexcept {return items_.begin();}
    const_iterator end() const noexcept {return items_.end();}
    iterator find(key_type key){return items_.find(key);}
    const_iterator find(key_type key) const {return items_.find(key);}
    bool contains(key_type key) const {return items_.contains(key);}
    WaitObject& at(key_type key){return items_.at(key);}
    const WaitObject& at(key_type key) const {return items_.at(key);}
    size_type size() const noexcept {return items_.size();}
    bool empty() const noexcept {return items_.empty();}
    template<class... Args> std::pair<iterator,bool> emplace(Args&&... args){
        auto result=items_.emplace(std::forward<Args>(args)...);
        if(!result.second)return result;
        const auto& object=result.first->second;bool identity=false,mutex=false;
        try{
            if(object.identity){++identities_[object.identity];identity=true;}
            if(counted_mutex(object)){++mutexes_[object.mutex];mutex=true;}
            if(object.kind==WaitObject::Kind::Timer || object.display_event)timers_.insert(result.first->first);
        }catch(...){
            if(identity)release(identities_,object.identity);
            if(mutex)release(mutexes_,object.mutex);
            items_.erase(result.first);throw;
        }
        return result;
    }
    size_type erase(key_type key){const auto at=items_.find(key);if(at==items_.end())return 0;erase(at);return 1;}
    iterator erase(iterator at){forget(at->first,at->second);return items_.erase(at);}
    iterator erase(const_iterator at){forget(at->first,at->second);return items_.erase(at);}
    const std::set<key_type>& timers() const noexcept {return timers_;}
    // 目前有幾個 handle 指向這個 semaphore／timer 狀態（identity）或 mutex 物件。
    size_type identity_references(std::uint64_t identity) const {const auto found=identities_.find(identity);return found==identities_.end()?0:found->second;}
    size_type mutex_references(std::uint64_t mutex) const {const auto found=mutexes_.find(mutex);return found==mutexes_.end()?0:found->second;}
    bool operator==(const WaitObjectTable&) const = default;
private:
    using count_type=std::unordered_map<std::uint64_t,size_type>;
    static bool counted_mutex(const WaitObject& object) noexcept {return object.kind==WaitObject::Kind::Mutex && object.mutex;}
    static void release(count_type& counts,std::uint64_t key){const auto found=counts.find(key);if(found!=counts.end() && !--found->second)counts.erase(found);}
    void forget(key_type key,const WaitObject& object){
        timers_.erase(key);
        if(object.identity)release(identities_,object.identity);
        if(counted_mutex(object))release(mutexes_,object.mutex);
    }
    map_type items_;
    std::set<key_type> timers_;
    count_type identities_,mutexes_;
};
// GPU 完成通知觸發的自動重設事件。Windows 設定事件時，正在等待的執行緒立刻被放行、事件隨即重設，因此連續兩次完成各放行一次；
// 引擎一輪可套用多個完成，等待者要到等待解析時才取走訊號，第二次設定會與第一次合併而遺失（以事件次數計算完成幀數的程式，
// 結束時永遠等不到最後一次）。這裡記下最近由完成通知設定的事件；是否要延後下一個完成見 WindowsServices::gpu_event_undelivered。
struct GpuEventDelivery {
    std::uint64_t handle{};std::chrono::steady_clock::time_point at{};
    void deliver(WaitObjectTable& objects,std::uint64_t event){
        const auto found=objects.find(event);if(found==objects.end())return;
        found->second.set_signal(true);if(!found->second.manual_reset){handle=event;at=std::chrono::steady_clock::now();}
    }
};
struct MutexObject {
    std::u16string name;
    std::uint64_t owner{};
    std::uint32_t recursion{};
    bool abandoned{};
    // 曾被取得過、以及釋放後又再被取得（反覆使用的工作鎖）。程式啟動後一直持有的鎖（單一執行個體判斷）永遠不會是 reused。
    bool acquired{},reused{};
    std::shared_ptr<SharedMutex> shared{};
    // 具名 mutex 的私有模式：共用物件已建立（供其他程序依名稱找到）但擁有權仍用上面的本地欄位；其他程序要用時由
    // WindowsServices::promote_named_mutex 發布到共用頁並移到 shared。
    std::shared_ptr<SharedMutex> dormant{};
    std::vector<std::uint8_t> security_descriptor{};
    bool operator==(const MutexObject&) const = default;
};
struct SortState {
    std::uint64_t base{}, size{}, compare{};
    std::vector<std::size_t> order, merged;
    std::size_t width{1}, left{}, middle{}, right{}, i{}, j{}, k{};
    bool active{}, waiting{};
    bool search{};
    std::uint64_t key{};
    // qsort_s／bsearch_s／_lfind_s 的比較器第一個參數是 context；_lfind／_lsearch 為線性搜尋，_lsearch 找不到時附加 key 並更新 *num。
    std::uint64_t context{}, count_cell{};
    bool contextual{}, linear{}, append{};
    bool operator==(const SortState&) const = default;
};
struct VirtualRegion {
    std::uint64_t size{};
    std::uint32_t protection{};
    bool placeholder{},replaced_placeholder{},write_watch{};
    std::set<std::uint64_t> written_pages{};
    bool operator==(const VirtualRegion&) const = default;
};
struct VirtualAddressRequirements {
    std::uint64_t lowest{},highest{},alignment{};
};
struct OfferedMemoryPage {
    Permissions permissions{};
    std::uint32_t priority{};
    bool discarded{};
    bool operator==(const OfferedMemoryPage&) const = default;
};
struct VirtualMemoryInformation {
    std::uint64_t base{},allocation{},size{};
    std::uint32_t initial{},state{},protection{},type{};
};
struct WmiValue {
    std::uint16_t type{};std::uint32_t cim{};std::uint64_t number{};std::u16string text;
    std::vector<std::uint8_t> bytes{};
    bool operator==(const WmiValue&) const = default;
};
using WmiRow=std::map<std::u16string,WmiValue>;
struct ComAuthenticationService {
    std::uint32_t authentication{},authorization{};
    std::optional<std::u16string> principal;
    bool operator==(const ComAuthenticationService&) const = default;
    static constexpr std::uint32_t local_default=10;
    static bool supports(std::uint32_t auth){return auth==local_default || auth==16;}
};
struct WmiObject {
    std::uint64_t original_proxy{}; // 私有代理持有原代理的一個引用，共用其物件與列舉位置。
    unsigned kind{},references{1};std::size_t cursor{};std::vector<WmiRow> rows;
    std::u16string name_space;
    std::vector<std::u16string> property_names;bool enumerating{};
    // 本機 COM 代理的 blanket 狀態；遠端認證資料仍交由真正的 IClientSecurity 提供者處理。
    std::uint32_t authn_service{10},authz_service{},authn_level{3},imp_level{3},security_capabilities{};
    bool operator==(const WmiObject&) const = default;
};
struct CriticalSection {
    std::uint64_t owner{}, debug{};
    std::uint32_t recursion{}, spin{};
    // 只在並行服務中以 atomic_ref 存取；協調者必須等所有 worker 返回才讀寫物件。
    std::uint32_t worker_guard{};
    // 可能有執行緒在等待此鎖（Critical／CriticalRetry／CRT lowio 重試／條件變數重新取得）。建立等待時（schedule 或單槽換手，
    // 皆在獨占映射鎖或全體靜止下）設定；worker 版 Leave 走訪確認沒有等待者才清除。只是加速提示，不屬鎖的語義狀態。
    bool waiters_hint{};
    // kernel32 臨界區段：擁有權只在客體結構（LockCount 字組＋RecursionCount／OwningThread），與 Win64 客體常式共用協定，
    // owner／recursion 不使用；公開於 CRT lowio 的臨界區段亦共用客體協定。
    // 宿主內部鎖（D3D11 裝置鎖、Media Foundation）維持 false，以宿主欄位為準。
    bool guest{};
    bool operator==(const CriticalSection& other) const noexcept {
        return owner==other.owner && debug==other.debug && recursion==other.recursion && spin==other.spin && worker_guard==other.worker_guard && guest==other.guest;
    }
};
struct SlimLock {
    std::uint64_t exclusive{};
    std::map<std::uint64_t,std::uint32_t> readers;
    bool operator==(const SlimLock&) const = default;
};
struct OnceInitialization {
    std::uint64_t owner{}, context{};
    bool complete{};
    bool operator==(const OnceInitialization&) const = default;
};
struct ProcessSnapshot {
    struct Process {
        std::uint32_t id{},parent{},threads{},priority{};std::u16string executable;
        bool operator==(const Process&) const = default;
    };
    std::vector<Process> processes;
    struct Module {
        std::uint64_t base{};std::uint32_t size{},references{};std::u16string path;
        bool operator==(const Module&) const = default;
    };
    std::vector<Module> modules;
    struct Thread {
        std::uint32_t id{},owner{},priority{};
        bool operator==(const Thread&) const = default;
    };
    std::vector<Thread> threads;
    // TH32CS_SNAPHEAPLIST：建立當下的程序堆積（第一個為預設堆積）。
    std::vector<std::uint64_t> heaps;
    std::u16string executable;
    std::uint32_t flags{};
    std::size_t process_cursor{}, thread_cursor{}, module_cursor{}, heap_cursor{};
    bool operator==(const ProcessSnapshot&) const = default;
};
struct CompletionPacket {
    std::uint64_t key{}, overlapped{}, status{};
    std::uint64_t bytes{}, wait_packet{};
    bool operator==(const CompletionPacket&) const = default;
};
// 完成封包的 NTSTATUS 對應 Win32 錯誤碼：GetQueuedCompletionStatus 的 GetLastError 與執行緒池 I/O 回呼的 IoResult 共用。
inline std::uint32_t completion_packet_error(std::uint64_t status){
    return !status ? 0
        : status==0xc0000017 ? 8 : status==0xc0000005 ? 998
        : status==0xc0000022 ? 5 : status==0xc0000054 ? 33
        : status==0xc0000011 ? 38 : status==0x80000005 ? 234
        : status==0xc000014b ? 109 : status==0xc00000b0 ? 233
        : status==0xc000020d ? 64 : status==0xc0000241 ? 1236
        : status==0xc000009a ? 1450 : status==0xc00000b5 ? 121
        : status==0x10c ? 1022 : status==0xc0000236 ? 1225
        : status==0xc000023c ? 1231 : status==0xc000023d ? 1232
        : status==0xc000020c ? 1226 : status==0xc000000d ? 87 : 995;
}
struct CompletionPort {
    std::deque<CompletionPacket> packets;
    std::uint32_t access{0x1f0003};
    bool operator==(const CompletionPort&) const = default;
};
struct EventProviderRegistration {
    std::array<std::uint8_t,16> id{};
    std::uint64_t callback{}, context{};
    std::vector<std::uint8_t> traits;
    bool use_descriptor_type{};
    bool classic{};
    std::vector<std::pair<std::uint64_t,std::array<std::uint8_t,16>>> trace_classes;
    bool operator==(const EventProviderRegistration&) const = default;
};
struct DirectorySearch {
    bool streams{};
    bool names{}; // FindFirstFileNameW：entries 為硬連結的磁碟區相對路徑
    std::vector<DirectoryEntry> entries;
    std::size_t cursor{};
    bool operator==(const DirectorySearch&) const = default;
};
struct AlignedAllocation {
    std::uint64_t base{}, size{}, alignment{}, offset{}; // offset：_aligned_offset_* 要求 (pointer+offset) 對齊。
    bool operator==(const AlignedAllocation&) const = default;
};
struct SymbolEntry {
    std::string name;
    std::uint64_t address{};
    std::uint32_t size{}, index{}, flags{}, tag{};
    bool operator==(const SymbolEntry&) const = default;
};
namespace pdb {struct Database;}
struct SymbolModule {
    RuntimeImage image;
    std::u16string name, image_name, loaded_image_name;
    std::vector<SymbolEntry> symbols;
    std::shared_ptr<const std::vector<std::uint8_t>> pending;
    std::uint32_t timestamp{}, checksum{}, machine{}, symbol_type{};
    bool no_symbols{}, virtual_module{}, invaded{};
    // 符號載入失敗已對 SymRegisterCallback 回報過（之後的查詢仍回錯誤，但不重複送 CBA_DEFERRED_SYMBOL_LOAD_FAILURE）。
    bool load_reported{};
    // 與映像 CodeView（GUID＋Age）相符的 PDB：符號與行號來源；pdb_name 為實際載入的路徑。
    // line_text 為 IMAGEHLP_LINE(W)64.FileName 指向的客體字串（依檔案索引，ANSI 與寬字元分開），隨模組卸載釋放。
    std::shared_ptr<const pdb::Database> pdb;std::u16string pdb_name;
    std::map<std::uint32_t,std::uint64_t> line_text,line_text_wide;
    // SymAddSourceStream(W) 提供的 srcsrv 資料（不持久保存）；非空時取代 PDB 內的 srcsrv 串流。
    std::vector<std::uint8_t> source_stream;
    bool operator==(const SymbolModule&) const = default;
};
struct SymbolSession {
    std::u16string search_path;
    std::set<std::uint64_t> modules;
    std::map<std::uint64_t,SymbolModule> images;
    std::uint64_t function_callback{}, function_context{};
    bool function_callback_active{};
    // SymRegisterFunctionEntryCallback（32 位元位址與 PVOID 內容）或 64 版。
    bool function_callback_legacy{};
    // SymRegisterCallback（1：IMAGEHLP_DEFERRED_SYMBOL_LOAD、PVOID）、64 版（2：ANSI、ULONG64）、W64（3：UTF-16）。
    std::uint64_t event_callback{}, event_context{};
    std::uint8_t event_kind{};
    // SymSetContext／SymSetScopeFrom*：目前的 IMAGEHLP_STACK_FRAME（InstructionOffset、ReturnOffset、FrameOffset、StackOffset）。
    std::array<std::uint64_t,4> scope{};
    // srcsrv token 的發出來源：位址 → {模組基底, 位元組數（含結尾 0）}。SymGetSourceFileToken 的 token 持續有效；
    // SymEnumSourceFileTokens 的 token 只在回呼期間有效，只保留最近一次列舉。
    std::map<std::uint64_t,std::pair<std::uint64_t,std::uint32_t>> source_tokens, enumerated_source_tokens;
    bool operator==(const SymbolSession&) const = default;
};
// 送給 SymRegisterCallback 回呼的事件：CBA_DEFERRED_SYMBOL_LOAD_START／COMPLETE／FAILURE、CBA_SYMBOLS_UNLOADED 帶模組資訊，
// CBA_SET_OPTIONS 帶選項值，CBA_DEBUG_INFO 帶文字。
struct SymbolCallbackEvent {
    std::uint64_t process{};
    std::uint32_t action{};
    std::uint64_t base{}, value{};
    std::uint32_t checksum{}, timestamp{};
    std::u16string text;
    bool operator==(const SymbolCallbackEvent&) const = default;
};
struct ComClassRegistration {
    std::array<std::uint8_t,16> clsid{};
    std::uint64_t object{}, apartment{}; // 0 是共用 MTA；STA 使用客體執行緒 ID。
    std::uint32_t context{}, flags{};
    bool pending{}, canceled{}, suspended{}, reserved{}, used{};
    bool operator==(const ComClassRegistration&) const = default;
};
// RpcBindingFromStringBinding 建立的用戶端 binding（字串欄位與 RpcBindingSetAuthInfoEx 設定）。
// 用戶端 binding：字串欄位、RpcBindingSetAuthInfo(Ex) 的認證資訊（identity、QOS 版本 1 的四個欄位）、通訊逾時（0～10，預設 5）與 RpcBindingSetOption 設定。
struct RpcBinding {std::u16string object,protocol,address,endpoint,options,principal;std::uint32_t authn_level{},authn_service{},authz_service{};
    std::uint64_t identity{};std::array<std::uint32_t,4> qos{};bool authenticated{},qos_set{};std::uint32_t com_timeout{5};std::map<std::uint32_t,std::uint64_t> settings;
    std::u16string entry_name; // I_RpcNsBindingSetEntryName 設定、RpcNsBindingInqEntryName 回報的名稱服務項目名稱
    bool operator==(const RpcBinding&)const=default;};
struct WinrtModule {std::u16string path{};std::uint32_t active{},references{1};bool unloading{};std::set<std::u16string> aliases{};bool operator==(const WinrtModule&)const=default;};
struct WinrtString {std::uint64_t data{};std::uint32_t length{},references{1};bool buffer{};bool operator==(const WinrtString&)const=default;}; // buffer：WindowsPreallocateStringBuffer 尚未 promote 的 HSTRING_BUFFER。
struct CrtLocaleCategory {
    std::u16string name{u"C"};
    std::uint32_t codepage{}, lcid{};
    unsigned maximum_character_bytes{1};
    std::array<bool,256> lead{},trail{};
    bool operator==(const CrtLocaleCategory&) const = default;
};
struct CrtLocaleObject {
    std::array<CrtLocaleCategory,6> categories;
    std::uint64_t storage{};
    bool legacy{};
    bool operator==(const CrtLocaleObject&) const = default;
};
struct RuntimeState {
    process_io::Counters io_counters;
    std::uint32_t startup_show{UINT32_MAX};bool startup_show_used{};
    std::optional<std::array<std::uint64_t,3>> startup_handles;
    std::optional<std::array<std::uint32_t,9>> native_startup_window;
    std::array<std::uint64_t,4> native_startup_text{}; // desktop/title 的 W 與 A 穩定位址。
    std::vector<std::uint8_t> startup_reserved2;
    std::uint64_t startup_reserved2_address{};unsigned startup_reserved2_pointer_bytes{};
    std::optional<std::uint32_t> job_exit_code;
    std::optional<std::uint32_t> shutdown_exit_code;
    std::optional<std::uint32_t> forced_exit_code()const noexcept{return job_exit_code?job_exit_code:shutdown_exit_code;}
    std::uint64_t observed_commit_peak{};
    std::uint32_t symbol_options{6};
    // SymSetExtendedOption（SYMOPT_EX_*，目前 4 種）與 SymSetParentWindow。
    std::array<bool,4> symbol_extended_options{};
    std::uint64_t symbol_parent_window{};
    // SymSetHomeDirectory 設定的家目錄（空字串為預設：dbghelp.dll 所在系統目錄）與 dir 為 NULL 時傳回的 ANSI／UTF-16 字串區塊。
    std::u16string symbol_home_directory;std::array<std::uint64_t,2> symbol_home_text{};
    // SymSrvStoreFile／StoreSupplement／GetSupplement／DeltaName 回傳的程序內緩衝區（ANSI、寬字元各一塊，下次呼叫時重新配置）。
    std::array<std::uint64_t,2> symbol_server_text{};
    std::map<std::uint64_t,SymbolSession> symbol_sessions;
    // SymRegisterCallback 事件回呼結束後要還原的 API 結果：事件區塊 → {結果, 錯誤碼, 是否 64 位元回傳}。
    std::map<std::uint64_t,std::array<std::uint64_t,3>> symbol_event_returns;
    // ImageLoad 配置的 LOADED_IMAGE；ImageUnload 只接受清單內的位址。
    std::set<std::uint64_t> imagehlp_images;
    // EnumerateLoadedModules* 回呼使用的模組路徑字串（ANSI／UTF-16），以完整路徑快取，整個程序期間有效。
    std::map<std::u16string,std::array<std::uint64_t,2>> loaded_module_names;
    unsigned processor_count{1};
    std::uint64_t process_affinity{1};
    std::uint32_t process_affinity_update_mode{}; // SetProcessAffinityUpdateMode（PROCESS_AFFINITY_ENABLE_AUTO_UPDATE）
    std::uint32_t shutdown_level{0x280}, shutdown_flags{};
    std::uint32_t dynamic_code_policy{}, child_process_policy{},signature_policy{};
    // 現代客體預設保留例外；顯式開啟 legacy callback filter 才忽略逸出 GUI 邊界的例外。
    std::uint32_t user_mode_exception_policy{};
    std::map<std::uint64_t,EventProviderRegistration> event_providers;
    std::uint64_t next_event_provider{1};
    std::uint32_t trace_message_sequence{},trace_instance_sequence{};
    std::array<std::uint64_t,2> winrt_oom_callbacks{}; // VC12 與通用 CRT 各自持有行程範圍的轉換常式。
    etw::TraceState traces;
    std::uint64_t processor_sample_clock{}, processor_sample_user{}, processor_sample_kernel{};
    std::uint64_t processor_user{}, processor_kernel{}, processor_idle{};
    bool processor_sample_initialized{};
    std::uint64_t process_creation_time{}, process_start_user{}, process_start_kernel{};
    std::map<std::uint64_t,DirectorySearch> directory_searches;
    NetworkState network;
    HttpState http;
    EventLogState eventlog;
    TlsState tls;
    CertificateState certificates;
    std::map<std::uint64_t,CompletionPort> completion_ports;
    std::map<std::uint64_t,ProcessSnapshot> process_snapshots;
    std::map<std::u16string,std::pair<std::u16string,std::u16string>> environment, crt_environment;
    std::map<std::u16string,std::pair<std::uint64_t,std::uint64_t>> crt_environment_slots;
    std::uint64_t environment_allocation{};
    std::vector<std::uint64_t> console_handlers;
    bool ignore_ctrl_c{};
    std::optional<std::uint8_t> conio_byte_pushback;
    std::optional<std::uint16_t> conio_wide_pushback;
    std::uint32_t crt_umask{};
    bool file_apis_ansi{true};
    bool registry_cache_disabled{},registry_user_cache_disabled{};
    std::map<std::uint32_t,std::u16string> registry_predefined_cache;
    // RegOverridePredefKey：本程序內預先定義機碼改對應到的機碼（複製當時 handle 的路徑、檢視與存取權）。
    std::map<std::uint32_t,RegistryHandle> registry_predefined_overrides;
    std::map<std::uint64_t,std::uint32_t> token_handles{};
    std::map<std::uint64_t,std::uint64_t> token_handle_objects;
    std::map<std::uint64_t,VirtualToken> token_objects;
    std::vector<std::uint8_t> process_security_descriptor,initial_thread_security_descriptor;
    std::uint64_t next_token_object{2};
    LsaState lsa;
    std::set<std::uint64_t> local_allocations, wts_allocations;
    // wtsapi32（windows_wts.cpp）：WTSFreeMemoryEx 的區塊型別、WTSOpenServer handle 與其 WTSWaitSystemEvent 事件（鍵 0 為 WTS_CURRENT_SERVER_HANDLE）、
    // 非同步 WTSSendMessage 的執行緒 handle 與參數區塊。
    std::map<std::uint64_t,std::uint32_t> wts_allocation_classes;
    std::map<std::uint64_t,std::uint64_t> wts_servers;
    std::uint64_t wts_next_server{0x57530000};
    std::vector<std::pair<std::uint64_t,std::uint64_t>> wts_async_messages;
    std::map<std::uint64_t, AlignedAllocation> aligned_allocations;
    std::map<std::uint64_t, VirtualRegion> virtual_regions;
    struct PageProtection {std::uint32_t mode{},initial{};bool operator==(const PageProtection&) const = default;};
    std::map<std::uint64_t,PageProtection> virtual_page_protections;
    std::map<std::uint64_t, OfferedMemoryPage> offered_memory_pages;
    // MEM_RESET 的內容完整性；內容丟棄／offer 後不能再聲稱 RESET_UNDO 成功。
    std::map<std::uint64_t, bool> reset_memory_pages;
    std::uint64_t next_virtual{0x1000000000};
    std::map<std::uint64_t, CryptoAlgorithm> crypto_algorithms;
    std::map<std::uint64_t, CryptoHashObject> crypto_hashes;
    std::map<std::uint64_t,LegacyCryptHash> legacy_crypto_hashes;
    std::map<std::uint64_t,LegacyCryptKey> legacy_crypto_keys;
    std::map<std::pair<std::uint64_t,std::uint32_t>,LegacyCryptKey> legacy_crypto_user_keys;
    std::map<std::uint64_t, CryptoKey> crypto_keys;
    std::uint32_t dhcp_startups{};
    std::uint32_t mcast_startups{}; // McastApiStartup／McastApiCleanup 的配對計數
    std::uint32_t dhcpv6_startups{}; // Dhcpv6CApiInitialize／Dhcpv6CApiCleanup 的配對計數
    std::map<WinTrustContextKey,WinTrustState> trust_states;
    std::map<std::uint64_t,CatalogAdmin> catalog_admins;
    std::map<std::uint64_t,CatalogContext> catalog_contexts;
    std::map<std::uint64_t,CatalogDocument> catalog_documents;
    std::set<std::uint64_t> storage_crypto_providers;
    std::map<std::uint64_t, StorageCryptoKey> storage_crypto_keys;
    std::map<std::uint64_t, std::vector<std::uint8_t>> crypto_secrets;
    std::uint64_t next_crypto_handle{0x80000};
    CrtFile standard_input;
    std::array<std::uint64_t,3> standard_handles{0x100,0x101,0x102};
    std::u16string console_input;
    std::vector<SortState> sorts;
    WaitObjectTable wait_objects;
    std::map<std::uint64_t, WaitObject> wait_states;
    WaitObject& wait_state(WaitObject& object){return object.identity?wait_states.at(object.identity):object;}
    const WaitObject& wait_state(const WaitObject& object)const{return object.identity?wait_states.at(object.identity):object;}
    bool wait_signaled(const WaitObject& object,const std::vector<std::uint64_t>& handles,bool all)const {
        const auto& signal=wait_state(object);if(!signal.signaled())return false;
        if(all && signal.kind==WaitObject::Kind::Semaphore){
            std::uint32_t required=0;for(auto handle:handles){const auto entry=wait_objects.find(handle);if(entry==wait_objects.end() || entry->second.kind!=WaitObject::Kind::Semaphore)continue;
                const auto& other=wait_state(entry->second);
                if((object.identity && entry->second.identity==object.identity) || &other==&signal || (signal.shared_event && other.shared_event && signal.shared_event->same_object(*other.shared_event)))++required;}
            return signal.available_count()>=required;
        }
        return true;
    }
    std::map<std::uint64_t,std::pair<std::vector<char>,std::size_t>> volume_searches;
    std::map<std::uint64_t,std::pair<std::vector<std::string>,std::size_t>> volume_mount_searches;
    std::map<std::uint64_t, MutexObject> mutex_objects;
    int wait_lock_descriptor(const WaitObject& object)const {
        if(const auto& signal=wait_state(object);signal.shared_event)return signal.shared_event->lock_descriptor();
        if(object.kind==WaitObject::Kind::Mutex){const auto& mutex=mutex_objects.at(object.mutex);if(mutex.shared)return mutex.shared->lock_descriptor();}
        return -1;
    }
    bool wait_ready(const WaitObject& object,const std::vector<std::uint64_t>& handles,bool all,std::uint64_t thread)const {
        if(object.kind!=WaitObject::Kind::Mutex)return wait_signaled(object,handles,all);
        const auto& mutex=mutex_objects.at(object.mutex);
        return mutex.shared?mutex.shared->available_locked(thread):!mutex.owner || mutex.owner==thread;
    }
    // 共用 event／號誌：單一物件的等待不取命名空間鎖、以原子操作直接取用（X64ARM_SHARED_WAIT_LOCK_FREE=0 關閉）。
    // 共用 mutex 的擁有權與多個共用物件的 WaitAll 仍在命名空間鎖下判斷與取得。命名空間鎖是整個 session 共用的 flock，
    // 其他程序（Steam 開啟具名物件時的存活掃描）持鎖數十毫秒到數秒時，遊戲每幀等待的具名事件不再跟著停住協調者。
    bool lock_free_wait_object(const WaitObject& object)const {
        static const bool enabled=[] {const auto* value=std::getenv("X64ARM_SHARED_WAIT_LOCK_FREE");return !value || std::string_view(value)!="0";}();
        return enabled && object.kind!=WaitObject::Kind::Mutex && wait_state(object).shared_event;
    }
    // 等待成立後取用：WaitAll 取用全部，其他只取 index 那一個。共用 event／號誌先以原子操作取用（可能已被其他等待者取走），
    // 取不到時回復已取得的部分並回傳 nullopt（呼叫端視為尚未就緒）；之後才取得 mutex 與本程序物件（呼叫端持有判斷時的鎖，不會失敗）。
    // 成功時回傳第一個被遺棄 mutex 的索引（沒有則 SIZE_MAX）。
    std::optional<std::size_t> acquire_wait_objects(const std::vector<std::uint64_t>& handles,bool all,std::size_t index,std::uint64_t thread){
        const auto selected=[&](std::size_t i){return all || i==index;};
        std::vector<SharedEvent*> taken;
        for(std::size_t i=0;i<handles.size();++i){
            if(!selected(i))continue;
            const auto found=wait_objects.find(handles[i]);if(found==wait_objects.end() || found->second.kind==WaitObject::Kind::Mutex)continue;
            const auto& signal=wait_state(found->second);if(!signal.shared_event || found->second.kind==WaitObject::Kind::MemoryResource)continue;
            if(!signal.shared_event->try_consume()){for(auto* event:taken)event->restore_consumed();return std::nullopt;}
            taken.push_back(signal.shared_event.get());
        }
        std::size_t abandoned=SIZE_MAX;
        for(std::size_t i=0;i<handles.size();++i){
            if(!selected(i))continue;
            const auto found=wait_objects.find(handles[i]);if(found==wait_objects.end())continue;
            if(found->second.kind!=WaitObject::Kind::Mutex){
                auto& signal=wait_state(found->second);
                if(!signal.shared_event || found->second.kind==WaitObject::Kind::MemoryResource)(void)signal.consume_signal();
                continue;
            }
            if(acquire_wait_object(found->second,thread).value_or(false) && abandoned==SIZE_MAX)abandoned=i;
        }
        return abandoned;
    }
    // 回傳 nullopt：共用 event／號誌的訊號已被其他等待者取走。否則回傳是否承接被遺棄的 mutex。
    std::optional<bool> acquire_wait_object(WaitObject& object,std::uint64_t thread){
        if(object.kind!=WaitObject::Kind::Mutex){if(!wait_state(object).consume_signal())return std::nullopt;return false;}
        auto& mutex=mutex_objects.at(object.mutex);
        if(mutex.shared)return mutex.shared->acquire_locked(thread);
        if(mutex.recursion==UINT32_MAX)throw HostCallFault("Mutex 遞迴持有次數超過上限");
        if(!mutex.owner){mutex.reused=mutex.reused || mutex.acquired;mutex.acquired=true;}
        const bool abandoned=mutex.abandoned;mutex.owner=thread;++mutex.recursion;mutex.abandoned=false;return abandoned;
    }
    std::map<std::uint64_t, std::pair<std::uint64_t, bool>> process_thread_handles;
    std::map<std::uint64_t,std::uint32_t> thread_handle_access;
    std::map<std::uint64_t,std::uint32_t> handle_flags;
    std::map<std::uint64_t,ObjectDirectoryHandle> object_directories;
    std::uint64_t named_object_directory{};
    std::int32_t thread_priority{};
    std::uint64_t next_wait_handle{0x50000};
    std::uint64_t allocate_wait_handle(){const auto handle=next_wait_handle;next_wait_handle+=4;return handle;}
    std::map<std::uint64_t, CrtFile> streams;
    std::map<std::uint32_t,std::uint64_t> descriptors;
    std::map<std::uint64_t,std::uint64_t> file_positions;
    std::map<std::uint64_t,FilePosition> win_file_positions;
    std::uint32_t next_descriptor{3};
    std::uint64_t lowio_table{},versioned_lowio_table{},bad_ioinfo{};
    std::array<std::uint64_t,256> lowio_blocks{},versioned_lowio_blocks{};
    bool lowio_standard_dirty{true};
    std::uint32_t max_stdio{512};
    std::map<std::uint32_t,std::uint64_t> stdio_slots;
    std::array<CrtFile,2> standard_output;
    std::array<std::uint64_t, 128> fls_callbacks{}, fls_values{};
    std::array<bool, 128> fls_used{};
    RuntimeImage image;
    std::uint64_t arena_next{0x1000};
    std::uint64_t arena_base{},arena_capacity{1024U*1024U};
    std::uint64_t argc_cell{}, argv_cell{}, environ_cell{}, fmode_cell{}, commode_cell{}, errno_cell{}, command_ansi{}, crt_nerr_cell{}, crt_errlist{};
    std::uint64_t wargv_cell{}, wenviron_cell{};
    std::uint32_t initial_argc{};
    std::array<std::uint64_t,2> initial_argv{},expanded_argv{};
    std::map<std::string, std::uint64_t> modules;
    std::map<std::uint64_t,RuntimeModule> loaded_modules;
    // PEB->Ldr：PEB_LDR_DATA 與各模組 LDR_DATA_TABLE_ENTRY 的客體位址，及最近一次發布的模組順序（見 publish_loader_data）。
    std::uint64_t loader_data{};std::map<std::uint64_t,std::uint64_t> loader_entries;std::vector<std::uint64_t> loader_published;
#ifdef X64ARM_HOST_SERVICES_TRANSLATION_IMAGE
    // 主程式 EXE 的來源身分：與 DLL 相同，供 resident AOT 記憶體快取以內容雜湊辨識。
    std::optional<TranslationImage> main_translation{};
#endif
    std::map<std::uint64_t,RuntimeImage> builtin_images;
    RuntimeCxxExceptions cxx_exceptions;
    std::vector<RuntimeFunctionTable> dynamic_function_tables;
    std::uint64_t next_function_table_handle{0x10000};
    std::map<std::uint64_t,Eh4Operation> eh4_operations;
    std::uint64_t next_eh4_operation{1};
    std::map<std::uint64_t,CrtJumpOperation> crt_jump_operations;
    std::uint64_t next_crt_jump_operation{1};
    std::map<std::uint64_t,RuntimeModule> resource_modules;
    // 每次 MLSetMLHInstance 都登記一筆，MLClearMLHInstance 僅移除一次登記。
    std::multimap<std::uint64_t,std::uint16_t> multilingual_modules;
    // 只有共用邊緣頁需要 reference count；大型配置內部的完整頁可整段映射／釋放。
    std::map<std::uint64_t,std::uint32_t> heap_pages;
    std::map<std::uint64_t,std::uint64_t> heap_generations;
    std::uint64_t next_heap_generation{1};
    std::set<std::uint64_t> main_dependencies;
    std::vector<std::uint64_t> module_order;
    // ntdll 的 DLL 卸載事件紀錄（RtlGetUnloadEventTrace／RtlGetUnloadEventTraceEx）：與 Windows 相同保留最近 64 筆的環，
    // 每次卸載依序號寫入 sequence%64。客體區塊在第一次查詢時配置（開頭依序是元素大小、元素個數、陣列指標，之後接陣列），
    // 之後每次卸載同步更新。Version 兩欄未解析版本資源，維持 0。
    struct UnloadEvent {std::uint64_t base{},size{};std::uint32_t sequence{},timestamp{},checksum{};std::u16string name;bool operator==(const UnloadEvent&) const=default;};
    static constexpr std::uint32_t unload_event_capacity=64;
    std::vector<UnloadEvent> unload_events;
    std::uint32_t unload_sequence{};
    std::uint64_t unload_trace_block{};
    static constexpr std::uint32_t unload_event_bytes(bool x86) noexcept {return x86?0x5cU:0x68U;}
    std::uint64_t unload_trace_array(bool x86) const noexcept {return unload_trace_block?unload_trace_block+(x86?12U:16U):0;}
    void write_unload_event(GuestMemory& memory,bool x86,const UnloadEvent& event) const {
        if(!unload_trace_block)return;
        const auto unit=x86?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        const auto at=unload_trace_array(x86)+std::uint64_t{event.sequence%unload_event_capacity}*unload_event_bytes(x86);
        memory.store(GuestAddress{at},bits,event.base);memory.store(GuestAddress{at+unit},bits,event.size);
        memory.store(GuestAddress{at+2*unit},32,event.sequence);memory.store(GuestAddress{at+2*unit+4},32,event.timestamp);memory.store(GuestAddress{at+2*unit+8},32,event.checksum);
        for(std::size_t i=0;i<32;++i)memory.store(GuestAddress{at+2*unit+12+i*2},16,i<31 && i<event.name.size()?event.name[i]:0);
        memory.store(GuestAddress{at+2*unit+12+64},32,0);memory.store(GuestAddress{at+2*unit+12+68},32,0);
    }
    std::map<std::uint64_t,ModuleOperation> module_operations;
    std::uint64_t next_module_operation{1}, next_module_base{0x180000000ULL};
    std::uint64_t loader_owner{};
    std::uint32_t loader_depth{};
    std::map<std::uint64_t,std::uint64_t> loader_lock_cookies;
    std::uint32_t next_loader_lock_cookie{1};
    std::map<std::uint64_t,DllNotificationRegistration> dll_notifications;
    std::uint64_t next_dll_notification_cookie{1};
    DiagnosticEvents module_events;
    std::filesystem::path application_source;
    std::u16string application_directory, dll_directory, native_dll_path;
    std::map<std::uint64_t,std::u16string> added_dll_directories;
    std::uint32_t default_dll_directories{};
    std::uint32_t search_path_mode{};
    std::u16string current_directory{u"C:\\"};
    std::array<bool,64> static_tls_slots{true};
    bool trap_unresolved_imports{};
    bool exclude_current_dll_directory{};
    std::array<std::uint32_t, 3> descriptor_modes{0x4000, 0x4000, 0x4000};
    std::uint64_t clock_ticks{};
    bool host_clock{};
    std::uint64_t host_clock_pending{};
    std::map<std::uint32_t,std::uint32_t> timer_periods;
    std::map<std::uint64_t,MultimediaFile> multimedia_files;
    std::vector<MultimediaProcedure> multimedia_procedures;
    std::uint64_t filetime_base{}, timezone_name{};
    std::uint64_t process_creation_clock_ticks{},system_time_anchor_ticks{},system_time_anchor_filetime{};
    std::uint32_t system_time_increment{10000},system_time_adjustment{10000};
    bool system_time_adjustment_disabled{true};
    std::shared_ptr<MachineClock> machine_clock;
    std::uint64_t local_system_filetime() const noexcept {
        if(system_time_adjustment_disabled)return filetime_base+clock_ticks;
        const auto elapsed=clock_ticks>=system_time_anchor_ticks?clock_ticks-system_time_anchor_ticks:0;
        const auto periods=elapsed/system_time_increment;
        if(system_time_adjustment && periods>(UINT64_MAX-system_time_anchor_filetime)/system_time_adjustment)return INT64_MAX;
        const auto result=system_time_anchor_filetime+periods*system_time_adjustment;
        const auto remainder=(elapsed%system_time_increment)*system_time_adjustment/system_time_increment;
        return result>INT64_MAX || remainder>static_cast<std::uint64_t>(INT64_MAX)-result?INT64_MAX:result+remainder;
    }
    MachineTime system_time_state() const noexcept {
        return machine_clock?machine_clock->snapshot(clock_ticks):MachineTime{local_system_filetime(),clock_ticks,0,system_time_increment,system_time_adjustment,system_time_adjustment_disabled};
    }
    // clock_ticks 剛由宿主單調時鐘刷新時使用（見 WindowsServices::retired），不重讀硬體計數器。
    MachineTime system_time_state_fresh() const noexcept {
        return machine_clock?machine_clock->snapshot_at(clock_ticks):MachineTime{local_system_filetime(),clock_ticks,0,system_time_increment,system_time_adjustment,system_time_adjustment_disabled};
    }
    std::uint64_t system_filetime() const noexcept {return system_time_state().filetime;}
    void detach_machine_clock() noexcept {
        if(!machine_clock)return;const auto time=system_time_state();clock_ticks=time.monotonic;filetime_base=time.filetime-clock_ticks;
        system_time_anchor_ticks=clock_ticks;system_time_anchor_filetime=time.filetime;system_time_increment=time.increment;system_time_adjustment=time.adjustment;system_time_adjustment_disabled=time.disabled;machine_clock.reset();
    }
    std::uint64_t system_deadline(std::uint64_t absolute) const noexcept {
        // 已到期時回傳本程序目前的單調時間；共用時鐘快照會重新讀取宿主時間而略超前 clock_ticks，
        // 呼叫端每次輪詢重算會讓期限永遠落在 clock_ticks 之後而不觸發。
        const auto time=system_time_state();const auto now=time.filetime,monotonic=time.monotonic;if(absolute<=now)return std::min(monotonic,clock_ticks);
        const auto delta=absolute-now;
        if(time.disabled)return delta>UINT64_MAX-monotonic?UINT64_MAX:monotonic+delta;
        if(!time.adjustment)return UINT64_MAX;
        const auto periods=delta/time.adjustment;
        if(periods>(UINT64_MAX-monotonic)/time.increment)return UINT64_MAX;
        const auto tail=(delta%time.adjustment)*time.increment;
        const auto remainder=tail/time.adjustment+(tail%time.adjustment!=0);
        const auto result=monotonic+periods*time.increment;
        return remainder>UINT64_MAX-result?UINT64_MAX:result+remainder;
    }
    std::map<std::uint64_t,std::uint64_t> tm_buffers;
    std::map<std::uint64_t,std::uint64_t> cvt_buffers; // 每執行緒 _ecvt／_fcvt 結果緩衝區
    std::uint32_t error_mode{};
    std::uint32_t wer_flags{};
    bool priority_boost_disabled{};
    std::uint32_t process_priority_class{0x20};
    bool process_background{};
    std::uint32_t process_power_control{},process_power_state{};
    std::map<std::uint64_t,bool> environment_blocks;
    std::shared_ptr<std::vector<std::uint32_t>> entropy{std::make_shared<std::vector<std::uint32_t>>()};
    std::map<std::uint64_t,LegacyCryptProvider> crypt_providers;
    std::uint64_t crypto_client_window{};
    std::size_t entropy_index{};
    // 與 entropy 相同，在 Interpreter／JIT 分支間共用原生隨機運算的結果。
    std::shared_ptr<std::map<std::pair<std::size_t,std::string>,std::vector<std::uint8_t>>> native_crypto_entropy{
        std::make_shared<std::map<std::pair<std::size_t,std::string>,std::vector<std::uint8_t>>>()};
    std::uint64_t pointer_cookie{};
    std::uint64_t next_activation_cookie{1};
    std::map<std::uint64_t,std::vector<std::pair<std::uint64_t,std::uint64_t>>> activation_stacks;
    std::uint64_t locale_name{}, locale_data{}, ctype_table{}, locale_names{}, initial_environ{}, initial_wenviron{};
    std::uint64_t crt_tempnam_sequence{}, crt_tmpnam_sequence{};
    std::array<std::uint64_t,2> crt_tmpnam_buffers{};
    std::map<std::uint64_t,CrtLocaleObject> crt_locales;
    std::uint64_t crt_current_locale{};
    // SetProcessPreferredUILanguages 設定的程序偏好 UI 語言（以 locale 名稱保存）。
    std::vector<std::u16string> preferred_ui_languages;
    // RtlSetProcessPlaceholderCompatibilityMode；一般程式預設看得到 placeholder（PHCM_EXPOSE_PLACEHOLDERS）。
    std::int8_t placeholder_mode{2};
    // SetProcessWorkingSetSizeEx 的硬性上下限旗標；預設兩者皆停用。SetSystemFileCacheSize 的設定（需要 SeIncreaseQuotaPrivilege）。
    std::uint32_t working_set_flags{0xa};
    // 程序共用的核心→使用者 instrumentation 入口；0 代表未註冊。
    std::uint64_t instrumentation_callback{};
    std::uint64_t file_cache_minimum{0x100000},file_cache_maximum{};std::uint32_t file_cache_flags{};
    // LZInit 開啟的壓縮檔：鍵為 LZ handle（400 起，最多 16 個），保存來源 HFILE、解壓後內容與讀取位置。
    struct LzFile {std::uint64_t file{};std::vector<std::uint8_t> data;std::uint64_t position{};bool operator==(const LzFile&)const=default;};
    std::map<std::uint32_t,LzFile> lz_files;
    // SetDefaultCommConfig 保存的各 COM 埠預設 DCB（28 位元組）。
    std::map<unsigned,std::array<std::uint8_t,28>> serial_defaults;
    std::map<std::uint64_t,std::uint64_t> crt_thread_locales;
    std::map<std::uint64_t,std::uint64_t> crt_locale_query_buffers;
    std::array<std::uint8_t,8> crt_implicit_mb_decode{},crt_implicit_mb_encode{};
    std::uint32_t crt_multibyte_codepage{65001};
    std::vector<CallbackFrame> callbacks;
    std::vector<std::uint64_t> exit_callbacks,quick_exit_callbacks;
    std::uint64_t purecall_handler{},terminate_handler{};
    std::uint64_t tls_exit_callback{};
    std::array<bool, 1088> tls_used{};
    std::array<std::uint64_t, 1088> tls_values{};
    std::map<std::uint64_t,WmiObject> wmi_objects;
    std::map<unsigned,std::uint64_t> wmi_vtables;
    std::optional<std::array<std::uint32_t,3>> com_security;
    std::vector<ComAuthenticationService> com_auth_services;
    void initialize_implicit_com_security(){
        if(!com_security){
            com_auth_services={{ComAuthenticationService::local_default,0,std::nullopt}};
            com_security=std::array<std::uint32_t,3>{3,3,0};
        }
    }
    std::map<std::uint64_t,WinrtString> winrt_strings;
    std::map<std::uint64_t,WinrtModule> winrt_modules;
    std::uint64_t winrt_empty_string{};
    std::map<std::uint64_t,RpcBinding> rpc_bindings;
    std::uint32_t timer_resolution{156250};bool timer_resolution_set{}; // NtSetTimerResolution（100 ns 單位）。
    std::map<std::uint64_t,std::uint32_t> heap_compatibility; // HeapSetInformation(HeapCompatibilityInformation)：0 標準、2 LFH。
    std::set<std::uint64_t> com_mta_usage_cookies; // CoIncrementMTAUsage：非空時 MTA 不隨最後一個 MTA 執行緒結束。
    ComMarshalBridge com_marshal;
    ComAgileBridge com_agile;
    ComContextBridge com_contexts;
    ComBindBridge com_bind;
    ComRotBridge com_rot;
    ComProxyBridge com_proxies;
    com_error::State com_errors;
    ComErrorBridge com_error_bridge;
    TypeLibraryBridge type_libraries;
    std::map<std::uint32_t,ComClassRegistration> com_classes;
    std::uint32_t next_com_class{1}, com_server_references{};
    bool com_classes_suspended{};
    std::map<std::uint64_t,std::pair<std::uint64_t,std::uint64_t>> private_heaps; // 最大容量、使用量
    std::map<std::uint64_t,std::uint64_t> heap_owners;
    std::map<std::uint64_t,CriticalSection> heap_locks;
    std::set<std::uint64_t> unserialized_heaps;
    std::map<std::uint64_t, CriticalSection> critical_sections;
    std::uint64_t msvcp_global_locks{}; // INIT_ONCE 與 STL 全域遞迴鎖；locale 沿用既有 CRT 鎖
    std::map<std::uint64_t, SlimLock> slim_locks;
    std::map<std::uint64_t, OnceInitialization> once_initializations;
    std::map<std::uint64_t, CriticalSection> file_locks;
    std::map<std::uint64_t,std::vector<CrtIoOperation>> crt_io_operations;
    std::uint64_t crt_io_next{1};
    std::map<unsigned, std::uint64_t> signals;
    RegistryState registry;
    std::uint64_t unhandled_filter{}, invalid_parameter_handler{}, math_handler{}, new_handler{};
    int new_mode{}, thread_locale{}, app_type{};
    int crt_error_mode{};
    std::uint32_t crt_abort_behavior{3};
    std::map<std::uint64_t,std::uint64_t> crt_redirects;
    bool exiting{};
    bool loader_shutdown{}; // LdrShutdownProcess 已送出 DLL_PROCESS_DETACH（結束流程不再重複主程式的 TLS 回呼）
    bool operator==(const RuntimeState&) const = default;
};
}
