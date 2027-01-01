#include "process_snapshot_page.hpp"
#include "windows_trace_peek.hpp"
#if defined(__APPLE__)
#include "../platform/macos/pc_sampler.hpp"
#endif
#include "kernel_clock_layout.h"
#include "shared_clock_page.hpp"
#include "event_waiter_match.hpp"
#include "idle_cost.hpp"
#include "cng_config_notify.hpp"
#include "cryptnet_cancel.hpp"
#include "crt_ctype_tables.hpp"
#include "crt_file_modes.hpp"
#include "crt_lowio_exports.hpp"
#include "msvcp_launch.hpp"
#include "msvcp_legacy_multibyte.hpp"
#include "msvcp_mp_integer.hpp"
#include "msvcp_future_exports.hpp"
#include "msvcp_sync_objects.hpp"
#include "concrt_identity.hpp"
#include "concrt_exception.hpp"
#include "concrt_resource.hpp"
#include "concrt_runtime_helpers.hpp"
#include "concrt_timer.hpp"
#include "msvcp_empty_base_assignment.hpp"
#include "msvcp_money_string_methods.hpp"
#include "msvcp_messages.hpp"
#include "msvcp_iostream_construction.hpp"
#include "msvcp_fstream_lifetime.hpp"
#include "msvcp_numpunct_lifetime.hpp"
#include "msvcp_locale_vectors.hpp"
#include "msvcp_locale_ids.hpp"
#include "ansi_codepage.hpp"
#include "d3d12_shader_pending.hpp"
#include "debug_semaphore.hpp"
#include <csignal>
#include <execinfo.h>
#include <fcntl.h>
#include <pthread.h>
#include <setjmp.h>
#include <unistd.h>
#include "x64arm/startup_profile.hpp"
#include "parallel_mapping_lock.hpp"
#include "heap_large_stats.hpp"
#include "service_thread_counts.hpp"
#include "x64arm/shared_wake_deferral.hpp"
#include "wasapi_interfaces.hpp"
#include "x64arm/resource_usage.hpp"
#include "x64arm/windows_services.hpp"
#include "windows_runtime_catalog.hpp"
#include "file_read_prefetch.hpp"
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#include "crt_program_data.hpp"
#include "windows_image_dump.hpp"
#include "service_callback_task.hpp"
#include "x64arm/windows_unwind.hpp"
#include "guest_heap_layout.hpp"
#include "windows_callback_stack.hpp"
#include "vectored_fast_frame.hpp"
#include "seh_fast_frame.hpp"
#include "wow64_work_list.hpp"
#include "resident_service_policy.hpp"
#include "gui_timing_layout.h"
#include "crt_library.hpp"
#include "crt_exit_exports.hpp"
#include "crt_exit_chain.hpp"
#include "builtin_export_aliases.hpp"
#include "crt_text_integer_exports.hpp"
#include "builtin_export_forwarders.hpp"
#include "builtin_numbered_exports.hpp"
#include "msvcp_lockit_exports.hpp"
#include "msvcp_tss.hpp"
#include "msvcp_xprec.hpp"
#include "msvcp_float_exports.hpp"
#include "ucrt_float_exports.hpp"
#include "crt_x87_exports.hpp"
#include "crt_port_io.hpp"
#include "msvcp_sto_fields.hpp"
#include "crt_nls_exports.hpp"
#include "msvcp_ctype_exports.hpp"
#include "msvcp_num_put_formats.hpp"
#include "msvcp_numeric_dispatch.hpp"
#include "msvcp_num_put_output.hpp"
#include "msvcp_num_get_tables.hpp"
#include "msvcp_time_get_fields.hpp"
#include "msvcp_numpunct.hpp"
#include "builtin_export_catalog.hpp"
#include "builtin_provider_families.hpp"
#include "msvcp90_string_exports.hpp"
#include "msvcp_numeric_limits.hpp"
#include "msvcp_yarn.hpp"
#include "msvcp_timevec.hpp"
#include "msvcp_container.hpp"
#include "msvcp10_codecvt.hpp"
#include "msvcp_legacy_codecvt_wide.hpp"
#include "msvcp_legacy_codecvt_links.hpp"
#include "msvcp_locimp_facet.hpp"
#include "msvcp_classic_locale.hpp"
#include "msvcp_legacy_codecvt.hpp"
#include "msvcp_legacy_locale_values.hpp"
#include "msvcp_mutex.hpp"
#include "msvcp_ostream_manip.hpp"
#include "msvcp_streamsize_manip.hpp"
#include "msvcp_locinfo_calendar.hpp"
#include "msvcp_locinfo_lifetime.hpp"
#include "msvcp_locinfo_words.h"
#include "msvcp_time_get_order.hpp"
#include "msvcp90_stream_exports.hpp"
#include "msvcp_string_stream_io.hpp"
#include "msvcp_stringbuf_exports.hpp"
#include "msvcp_standard_init.hpp"
#include "msvcp_ios_base_exports.hpp"
#include "msvcp_ios_locale_exports.hpp"
#include "msvcp_istream_manip.hpp"
#include "msvcp_stream_number.hpp"
#include "msvcp_stream_insert.hpp"
#include "msvcp_stream_lifetime.hpp"
#include "msvcp_fstream_access.hpp"
#include "msvcp_istream_get.hpp"
#include "msvcp_stream_position_exports.hpp"
#include "msvcp_streambuf_cursor_exports.hpp"
#include "msvcp_streambuf_io_exports.hpp"
#include "msvcp_tr2_files.hpp"
#include "guest_mf_image.hpp"
#include "guest_hid_arrays_code.hpp"
#include "guest_usb_descriptors_code.hpp"
#include "guest_icu_character_code.hpp"
#include "guest_icu_trie_code.hpp"
#include "guest_icu_string_code.hpp"
#include "guest_icu_text_code.hpp"
#include "guest_icu_case_code.hpp"
#include "guest_icu_normalization_code.hpp"
#include "guest_icu_converter_catalog_code.hpp"
#include "icu_converter_catalog_guest.hpp"
#include "icu_default_converter_layout.hpp"
#include "guest_icu_enumeration_code.hpp"
#include "icu_enumeration_guest.hpp"
#include "guest_icu_locale_code.hpp"
#include "icu_locale_guest.hpp"
#include "guest_icu_currency_code.hpp"
#include "icu_currency_guest.hpp"
#include "guest_icu_calendar_code.hpp"
#include "icu_calendar_guest.hpp"
#include "guest_icu_date_pattern_code.hpp"
#include "icu_date_pattern_guest.hpp"
#include "guest_icu_number_code.hpp"
#include "icu_number_guest.hpp"
#include "guest_icu_date_format_code.hpp"
#include "icu_date_format_guest.hpp"
#include "guest_icu_formatted_code.hpp"
#include "icu_formatted_guest.hpp"
#include "guest_icu_bidi_code.hpp"
#include "icu_bidi_guest.hpp"
#include "guest_icu_charset_detection_code.hpp"
#include "icu_charset_detection_guest.hpp"
#include "guest_icu_region_code.hpp"
#include "icu_region_guest.hpp"
#include "guest_icu_idna_code.hpp"
#include "icu_idna_guest.hpp"
#include "guest_icu_time_scale_code.hpp"
#include "icu_time_scale_guest.hpp"
#include "guest_icu_numbering_system_code.hpp"
#include "icu_numbering_system_guest.hpp"
#include "guest_icu_gender_code.hpp"
#include "icu_gender_guest.hpp"
#include "guest_icu_display_names_code.hpp"
#include "icu_display_names_guest.hpp"
#include "guest_icu_resources_code.hpp"
#include "icu_resources_guest.hpp"
#include "guest_crt_mbc_code.hpp"
#include "guest_crt_complex_code.hpp"
#include "crt_output_format_guest.hpp"
#include "crt_locale_contexts.hpp"
#include "guest_crt_output_format_code.hpp"
#include "crt_search_guest.hpp"
#include "crt_legacy_type_info.hpp"
#include "crt_std_new_handler.hpp"
#include "msvcp_atexit.hpp"
#include "crt_token_exports.hpp"
#include "shell_scan_guest.hpp"
#include "guest_shell_scan_code.hpp"
#include "guest_apphelp_sdb_code.hpp"
#include "guest_comctl_array_code.hpp"
#include "guest_propsys_scalar_code.hpp"
#include "guest_propsys_bag_code.hpp"
#include "guest_propsys_memstore_code.hpp"
#include "guest_bluetooth_sdp_code.hpp"
#include "guest_msvcp_lockit_code.hpp"
#include "guest_msvcp_facet_dispatch_code.hpp"
#include "guest_msvcp_numeric_lifetime_code.hpp"
#include "guest_msvcp_money_io_code.hpp"
#include "guest_msvcp_float_parts_code.hpp"
#include "msvcp_special_math_abi.hpp"
#include "guest_msvcp_collate_code.hpp"
#include "guest_msvcp_num_base_code.hpp"
#include "guest_msvcp_classic_locale_code.hpp"
#include "guest_msvcp_fstream_code.hpp"
#include "guest_msvcp_iostream_code.hpp"
#include "msvcp_legacy_decimal_exports.hpp"
#include "guest_crt_search_code.hpp"
#include "guest_crt_integer_text_code.hpp"
#include "guest_rtl_large_integer_code.hpp"
#include "guest_fsrtl_mcb_code.hpp"
#include "guest_ndis_buffers_code.hpp"
#include "fsrtl_mcb_guest.hpp"
#include "ndis_buffers_guest.hpp"
#include "guest_rtl_range_code.hpp"
#include "rtl_range_guest.hpp"
#include "crt_complex_guest.hpp"
#include "guest_crtdll_text_code.hpp"
#include "crtdll_text_guest.hpp"
#include "crt_uchar_exports.hpp"
#include "crt_secure_fill_exports.hpp"
#include "msvc_exception_exports.hpp"
#include "icu_normalization_guest.hpp"
#include "icu_case_guest.hpp"
#include "icu_string_guest.hpp"
#include "icu_text_guest.hpp"
#include "icu_trie_guest.hpp"
#include "guest_mf_buffer.hpp"
#include "guest_xaudio.hpp"
#include "guest_d3d9_formats.hpp"
#include "guest_com_agile.hpp"
#include "guest_adsi_enumerator_code.hpp"
#include "guest_concrt_queue.hpp"
#include "guest_vcomp_code.hpp"
#include "guest_d3dx_thread_pump_code.hpp"
#include "x64arm/pe_loader.hpp"
#include "windows_scalar_math.hpp"
#include "guest_scalar_math_code.hpp"
#include "guest_thread_code.hpp"
#include "kernel_identity.hpp"
#include "guest_thread_x86_code.hpp"
#include "d3d12_descriptor_layout.h"
#include "guest_tls.hpp"
#include "guest_io_completion_code.hpp"
#include "io_wait_policy.hpp"
#include "x64arm/entry_runtime_profile.hpp"
#include "x64arm/interpreter.hpp"
#include "windows_crt_character.hpp"
#include "windows_locale_data.hpp"
#include "windows_display_identity.hpp"
#include "monotonic_clock.hpp"
#include "x64arm/windows_api_sets.hpp"
#include "x64arm/windows_raw_input.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/windows_cpu_time.hpp"
#include "x64arm/processor_information.hpp"
#include "x64arm/windows_security_attributes.hpp"
#include "x64arm/security_descriptor.hpp"
#include "x64arm/security_access.hpp"
#include "windows_globalroot_path.hpp"
#include "file_open_prefetch.hpp"
#include "pipeline_shader_prepare.hpp"
#include "heap_state_writer.hpp"
#include "windows_profile_security.hpp"
#include "windows_processor_features.hpp"
#include "x64arm/system_performance.hpp"
#include "x64arm/windows_version.hpp"
#include <algorithm>
#include <deque>
#include <array>
#include <cctype>
#include <bit>
#include <atomic>
#include <unordered_set>
#include <cstdio>
#include <unistd.h>
#include <cstdlib>
#include <chrono>
#include <charconv>
#include <map>
#include <optional>
#include <random>
#include <tuple>
#include <unordered_map>

#include <shared_mutex>
#include "autorelease_scope.hpp"
namespace x64arm::detail {void peek_idle_invalidate() noexcept;}
namespace x64arm::detail {std::atomic<bool>& d3d11_stream_full_request() noexcept;} // d3d11_command_stream.inc
namespace x64arm::detail {bool d3d11_device_creation_service(std::string_view) noexcept;} // windows_d3d11.cpp
// 定義於 windows_rtti.cpp：RTTI 轉型的純計算版（worker 與協調者本地路徑共用）。
namespace x64arm {std::optional<std::uint64_t> rtti_dynamic_cast_x64(const GuestMemory& memory,std::uint64_t object,std::uint64_t vf_delta,std::uint64_t source_type,std::uint64_t target_type) noexcept;
std::optional<std::uint64_t> rtti_cast_to_void(const GuestMemory& memory,std::uint64_t object,bool x86) noexcept;}
namespace x64arm::detail {bool api_ring_enabled() noexcept;void api_ring_record(std::uint64_t rsp,std::uint64_t rip,std::uint64_t first,std::uint64_t second) noexcept;
    std::vector<std::pair<std::uint64_t,std::array<std::uint64_t,4>>> api_ring_all();}
namespace x64arm::detail {std::atomic<std::uint64_t>& worker_close_stub() noexcept;bool worker_close_tail_enabled() noexcept;ParallelMappingLock& parallel_mapping_mutex() noexcept;void stream_timing_dump(std::FILE*) noexcept;void worker_exception_dump(std::FILE*) noexcept;}
namespace x64arm {
bool d3d12_fence_events_any(const D3D12State&,const std::function<bool(std::uint64_t)>&);
bool d3d12_private_callbacks(const D3D12State&,std::uint64_t,bool);
}
namespace x64arm {
namespace {
// 診斷（X64ARM_DEBUG_HOST_FAULT=<檔案>，預設關閉）：宿主 SIGSEGV／SIGBUS／SIGABRT／SIGILL／SIGTRAP 時把訊號、位址、執行緒與
// 呼叫堆疊附加到檔案，再交給原本的處理程序（客體記憶體錯誤仍由既有處理程序承接）。用於子程序在宿主層級崩潰、沒有留下停止原因，
// 且系統當機報告因數量上限未產生的情形（abort、斷言與 __builtin_trap 也要涵蓋）。
constexpr std::array<int,5> host_fault_signals{SIGSEGV,SIGBUS,SIGABRT,SIGILL,SIGTRAP};
struct sigaction host_fault_previous[host_fault_signals.size()];int host_fault_fd=-1;
void host_fault_handler(int sig,siginfo_t* info,void* context){
    if(host_fault_fd>=0){
        std::uint64_t thread=0;(void)::pthread_threadid_np(nullptr,&thread);
        char header[160];const int length=std::snprintf(header,sizeof(header),"signal=%d address=%p pid=%d host_thread=%llu\n",sig,info?info->si_addr:nullptr,
            static_cast<int>(::getpid()),static_cast<unsigned long long>(thread));
        if(length>0)(void)::write(host_fault_fd,header,static_cast<std::size_t>(length));
        void* frames[64];const int count=::backtrace(frames,64);::backtrace_symbols_fd(frames,count,host_fault_fd);
    }
    std::size_t index=0;while(index+1<host_fault_signals.size() && host_fault_signals[index]!=sig)++index;
    const auto& previous=host_fault_previous[index];
    if((previous.sa_flags&SA_SIGINFO) && previous.sa_sigaction){previous.sa_sigaction(sig,info,context);return;}
    if(!(previous.sa_flags&SA_SIGINFO) && previous.sa_handler!=SIG_DFL && previous.sa_handler!=SIG_IGN && previous.sa_handler){previous.sa_handler(sig);return;}
    ::signal(sig,SIG_DFL);
}
void install_host_fault_diagnostic(){
    static std::once_flag once;std::call_once(once,[]{
        const char* path=std::getenv("X64ARM_DEBUG_HOST_FAULT");if(!path || !*path)return;
        host_fault_fd=::open(path,O_WRONLY|O_CREAT|O_APPEND|O_CLOEXEC,0600);if(host_fault_fd<0)return;
        struct sigaction action{};action.sa_sigaction=host_fault_handler;action.sa_flags=SA_SIGINFO|SA_ONSTACK;sigemptyset(&action.sa_mask);
        for(std::size_t index=0;index<host_fault_signals.size();++index)::sigaction(host_fault_signals[index],&action,&host_fault_previous[index]);
    });
}
// 宿主執行緒的受保護複製（detail::guarded_host_copy）：只有已登錄複製框架的執行緒在複製期間發生 SIGSEGV／SIGBUS 時，
// 跳回複製起點回報失敗；其他故障照原順序交給先前的處理程序。核心的客體 MMU 處理器安裝較晚，非客體故障會轉交到這裡，
// 客體 worker 的熱故障路徑不經過此處。框架以 pthread 鍵登錄（訊號處理器內不觸發執行緒區域變數的延遲配置）。
struct GuardedCopyFrame {jmp_buf env;};
pthread_key_t guarded_copy_key{};std::atomic<bool> guarded_copy_ready{};
struct sigaction guarded_copy_previous[2];
void guarded_copy_handler(int sig,siginfo_t* info,void* context){
    if(auto* frame=static_cast<GuardedCopyFrame*>(::pthread_getspecific(guarded_copy_key))){
        // _longjmp 不還原訊號遮罩：先解除處理器期間自動封鎖的兩個訊號，之後的故障才不會直接終止程序。
        sigset_t unblock;sigemptyset(&unblock);sigaddset(&unblock,SIGSEGV);sigaddset(&unblock,SIGBUS);
        (void)::pthread_sigmask(SIG_UNBLOCK,&unblock,nullptr);
        _longjmp(frame->env,1);
    }
    const auto& previous=guarded_copy_previous[sig==SIGBUS?1:0];
    if((previous.sa_flags&SA_SIGINFO) && previous.sa_sigaction){previous.sa_sigaction(sig,info,context);return;}
    if(!(previous.sa_flags&SA_SIGINFO) && previous.sa_handler!=SIG_DFL && previous.sa_handler!=SIG_IGN && previous.sa_handler){previous.sa_handler(sig);return;}
    ::signal(sig,SIG_DFL);
}
void install_guarded_host_copy(){
    static std::once_flag once;std::call_once(once,[]{
        if(::pthread_key_create(&guarded_copy_key,nullptr)!=0)return;
        struct sigaction action{};action.sa_sigaction=guarded_copy_handler;action.sa_flags=SA_SIGINFO;
        sigemptyset(&action.sa_mask);sigaddset(&action.sa_mask,SIGSEGV);sigaddset(&action.sa_mask,SIGBUS);
        if(::sigaction(SIGSEGV,&action,&guarded_copy_previous[0])!=0)return;
        if(::sigaction(SIGBUS,&action,&guarded_copy_previous[1])!=0){::sigaction(SIGSEGV,&guarded_copy_previous[0],nullptr);return;}
        guarded_copy_ready.store(true,std::memory_order_release);
    });
}
}
namespace detail {
// 來源或目的頁不可存取（客體釋放、MMU 別名撤銷、唯讀別名）時回傳 false，不讓宿主程序崩潰。處理器未安裝時退回一般複製。
__attribute__((noinline)) bool guarded_host_copy(void* destination,const void* source,std::size_t size) noexcept {
    if(!size)return true;
    if(!guarded_copy_ready.load(std::memory_order_acquire)){std::memcpy(destination,source,size);return true;}
    GuardedCopyFrame frame;
    void* const previous=::pthread_getspecific(guarded_copy_key);
    if(_setjmp(frame.env)){(void)::pthread_setspecific(guarded_copy_key,previous);return false;}
    (void)::pthread_setspecific(guarded_copy_key,&frame);
    std::memcpy(destination,source,size);
    (void)::pthread_setspecific(guarded_copy_key,previous);
    return true;
}
}
WindowsServices::WindowsServices() {
    startup_profile::Scope phase("services","construct_body",true);
    install_host_fault_diagnostic();
#if defined(__APPLE__)
    detail::start_pc_sampler();
#endif
    install_guarded_host_copy();
    native_angle_=make_native_angle();
    if(const auto* trace=std::getenv("X64ARM_TRACE_SERVICES"))trace_services_=trace;
    if(const auto* counts=std::getenv("X64ARM_SERVICE_COUNTS");counts && *counts){service_counts_enabled_=true;if(std::string_view(counts)!="1")service_counts_directory_=counts;}
    if(const auto* setting=std::getenv("X64ARM_SERVICE_COUNTS_SAMPLE_BITS");service_counts_enabled_ && setting){
        const std::string_view text(setting);unsigned bits{};
        const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),bits);
        if(error==std::errc{} && end==text.data()+text.size() && bits>=4 && bits<=20)worker_service_sample_bits_=bits;
    }
    if(const auto* libraries=std::getenv("X64ARM_NATIVE_LIBRARIES"))native_libraries_.configure(libraries);
}
namespace {
void report_guard_statistics() noexcept;
// 診斷（X64ARM_SERVICE_COUNTS）：協調者本地服務（resident_coordinated_service，含交回完整路徑者）依進入點累計次數與牆鐘時間（含等獨占映射鎖）。
// CPU 陷阱續行的進入點是客體指令位址，改以「0xf…｜陷阱代碼」歸為一類。只有協調者執行緒讀寫。
// 本地 D3D12 服務等圖形鎖的統計（X64ARM_SERVICE_COUNTS）：outside＝已放開映射鎖後等待，inside＝持獨占映射鎖等待（擋住全部 worker）。只由協調者寫入。
struct LocalGraphicsWait {
    std::uint64_t outside{},outside_ns{},inside{},inside_ns{};
    void record(bool held,std::chrono::steady_clock::duration spent){
        const auto ns=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(spent).count());
        (held?inside:outside)+=1;(held?inside_ns:outside_ns)+=ns;
    }
};
LocalGraphicsWait& local_graphics_wait(){static LocalGraphicsWait value;return value;}
std::unordered_map<std::uint64_t,std::array<std::uint64_t,2>>& coordinated_local_counts(){static std::unordered_map<std::uint64_t,std::array<std::uint64_t,2>> value;return value;}
}
namespace detail {std::array<std::uint64_t,96>& resolve_full_reasons() noexcept;} // windows_threads.cpp
void WindowsServices::dump_service_counts() {
    service_count_dumped_=std::chrono::steady_clock::now();
    FILE* out=stderr;std::string path;
    if(!service_counts_directory_.empty()){
        path=service_counts_directory_+"/service-counts-"+std::to_string(process_id())+".txt.tmp";
        out=std::fopen(path.c_str(),"w");if(!out)return;
    }
    const auto dump=[&](const char* label,const std::unordered_map<std::uint64_t,ServiceCount>& counts,bool sampled=false){
        std::vector<std::pair<std::uint64_t,ServiceCount>> rows(counts.begin(),counts.end());
        std::uint64_t calls=0,ns=0;for(const auto& [rip,c]:rows){calls+=c.calls;ns+=c.ns;}
        std::fprintf(out,"[service_counts] pid=%llu kind=%s entries=%zu calls=%llu ns=%llu\n",static_cast<unsigned long long>(process_id()),label,rows.size(),
            static_cast<unsigned long long>(calls),static_cast<unsigned long long>(ns));
        std::sort(rows.begin(),rows.end(),[](const auto& a,const auto& b){return a.second.ns>b.second.ns;});
        // 預設只列耗時前 64 項；X64ARM_SERVICE_COUNTS_TOP 可放寬，用來確認少量呼叫（例如輸入擷取 API）是否發生。
        static const std::size_t top=[] {const auto* value=std::getenv("X64ARM_SERVICE_COUNTS_TOP");const auto parsed=value?std::strtoull(value,nullptr,10):0;return parsed?static_cast<std::size_t>(parsed):std::size_t{64};}();
        for(std::size_t n=0;n<rows.size() && n<top;++n){
            const auto symbol=name(GuestAddress{rows[n].first});
            if(sampled){
                const auto& [rip,count]=rows[n];
                std::fprintf(out,"[service_counts]   %s rip=0x%llx samples=%llu ns=%llu cpu_ns=%llu mapping_wait_ns=%llu name=%.*s\n",
                    label,static_cast<unsigned long long>(rip),static_cast<unsigned long long>(count.calls),
                    static_cast<unsigned long long>(count.ns),static_cast<unsigned long long>(count.cpu_ns),
                    static_cast<unsigned long long>(count.mapping_wait_ns),static_cast<int>(symbol.size()),symbol.data());
                continue;
            }
            std::fprintf(out,"[service_counts]   %s rip=0x%llx calls=%llu ns=%llu avg_ns=%llu refused=%llu name=%.*s\n",label,static_cast<unsigned long long>(rows[n].first),
                static_cast<unsigned long long>(rows[n].second.calls),static_cast<unsigned long long>(rows[n].second.ns),
                static_cast<unsigned long long>(rows[n].second.calls?rows[n].second.ns/rows[n].second.calls:0),
                static_cast<unsigned long long>(rows[n].second.refused),static_cast<int>(symbol.size()),symbol.data());
        }
    };
    dump("boundary",service_counts_);
    {std::unordered_map<std::uint64_t,ServiceCount> local;
        for(const auto& [rip,item]:coordinated_local_counts()){auto& to=local[rip];to.calls=item[0];to.ns=item[1];}
        dump("coordinated",local);}
    {std::lock_guard lock(*worker_service_counts_mutex_);
        if(worker_service_sample_bits_)std::fprintf(out,"[service_counts] worker_sample_bits=%u\n",worker_service_sample_bits_);
        dump(worker_service_sample_bits_?"worker_sample":"worker",worker_service_counts_,worker_service_sample_bits_!=0);
        for(const auto& [key,item]:detail::worker_thread_service_counts()){const auto symbol=name(GuestAddress{key.second});
            std::fprintf(out,"[service_counts]   thread=%u rip=0x%llx calls=%llu ns=%llu name=%.*s\n",key.first,static_cast<unsigned long long>(key.second),
                static_cast<unsigned long long>(item[0]),static_cast<unsigned long long>(item[1]),static_cast<int>(symbol.size()),symbol.data());}}
    {const auto& s=detail::ParallelMappingLock::stats();
        {const auto& wait=local_graphics_wait();std::fprintf(out,"[service_counts] local_graphics_wait outside=%llu outside_ns=%llu inside=%llu inside_ns=%llu\n",
            static_cast<unsigned long long>(wait.outside),static_cast<unsigned long long>(wait.outside_ns),static_cast<unsigned long long>(wait.inside),static_cast<unsigned long long>(wait.inside_ns));}
        std::fprintf(out,"[service_counts] mapping_lock writer_locks=%llu writer_hold_ns=%llu writer_drain_ns=%llu reader_waits=%llu reader_wait_ns=%llu reader_yields=%llu drain_handoffs=%llu reader_handoffs=%llu\n",
            static_cast<unsigned long long>(s.writer_locks.load()),static_cast<unsigned long long>(s.writer_hold_ns.load()),static_cast<unsigned long long>(s.writer_drain_ns.load()),
            static_cast<unsigned long long>(s.reader_waits.load()),static_cast<unsigned long long>(s.reader_wait_ns.load()),static_cast<unsigned long long>(s.reader_yields.load()),
            static_cast<unsigned long long>(s.drain_handoffs.load()),static_cast<unsigned long long>(s.reader_handoffs.load()));
        // 位址含 ASLR 位移；附上主映像位移，離線以 atos -l <0x100000000+slide> 還原呼叫點。
        std::fprintf(out,"[service_counts] image_slide=%#llx\n",static_cast<unsigned long long>(_dyld_get_image_vmaddr_slide(0)));
        for(const auto& site:detail::ParallelMappingLock::sites())if(const auto* address=site.address.load(std::memory_order_acquire)){
            char caller[24];std::snprintf(caller,sizeof caller,"%p",address);
            std::fprintf(out,"[service_counts] mapping_lock_site address=%s locks=%llu drain_ns=%llu hold_ns=%llu blocked=%llu blocked_ns=%llu blocked_graphics=%llu blocked_graphics_ns=%llu drain_long=%llu drain_long_ns=%llu hold_long=%llu hold_long_ns=%llu\n",
                site.text.load()?static_cast<const char*>(address):caller,
                static_cast<unsigned long long>(site.locks.load()),static_cast<unsigned long long>(site.drain_ns.load()),static_cast<unsigned long long>(site.hold_ns.load()),
                static_cast<unsigned long long>(site.blocked.load()),static_cast<unsigned long long>(site.blocked_ns.load()),
                static_cast<unsigned long long>(site.blocked_graphics.load()),static_cast<unsigned long long>(site.blocked_graphics_ns.load()),
                static_cast<unsigned long long>(site.drain_long.load()),static_cast<unsigned long long>(site.drain_long_ns.load()),
                static_cast<unsigned long long>(site.hold_long.load()),static_cast<unsigned long long>(site.hold_long_ns.load()));}
        // what：最高位元為記號時是核心函式的返回位址（核心查區域表的讀鎖）、2＝常駐純量服務，其餘為 worker 服務的進入點。
        const auto reader_name=[&](std::uint64_t what){
            if(what>>63){char text[32];std::snprintf(text,sizeof text,"host:0x%llx",static_cast<unsigned long long>(what&~(UINT64_C(1)<<63)));return std::string(text);}
            return what<16?std::string(what==1?"(核心區域表)":what==2?"(常駐純量)":"(其他)"):std::string(name(GuestAddress{what}));
        };
        {const auto& heap=detail::heap_large_stats();
         std::fprintf(out,"[service_counts] heap_large requests=%llu huge=%llu reused=%llu freed=%llu retained=%llu evicted=%llu\n",static_cast<unsigned long long>(heap.requests),
            static_cast<unsigned long long>(heap.huge),static_cast<unsigned long long>(heap.reused),static_cast<unsigned long long>(heap.freed),
            static_cast<unsigned long long>(heap.retained),static_cast<unsigned long long>(heap.evicted));}
        for(const auto& item:detail::ParallelMappingLock::held())if(const auto what=item.what.load()){
            const auto symbol=reader_name(what);
            std::fprintf(out,"[service_counts] mapping_held_reader count=%llu wall_ns=%llu cpu_ns=%llu name=%s\n",static_cast<unsigned long long>(item.count.load()),
                static_cast<unsigned long long>(item.wall_ns.load()),static_cast<unsigned long long>(item.cpu_ns.load()),symbol.c_str());}
        for(const auto& item:detail::ParallelMappingLock::drained())if(const auto what=item.what.load()){
            const auto symbol=reader_name(what);
            std::fprintf(out,"[service_counts] mapping_drain_reader count=%llu ns=%llu long=%llu long_ns=%llu name=%.*s\n",static_cast<unsigned long long>(item.count.load()),
                static_cast<unsigned long long>(item.ns.load()),static_cast<unsigned long long>(item.long_count.load()),static_cast<unsigned long long>(item.long_total.load()),
                static_cast<int>(symbol.size()),symbol.data());}
        for(const auto& item:detail::ParallelMappingLock::waited_readers())if(const auto what=item.what.load()){
            const auto symbol=reader_name(what);
            std::fprintf(out,"[service_counts] mapping_waited_reader count=%llu ns=%llu graphics=%llu graphics_ns=%llu name=%s\n",static_cast<unsigned long long>(item.count.load()),
                static_cast<unsigned long long>(item.ns.load()),static_cast<unsigned long long>(item.long_count.load()),static_cast<unsigned long long>(item.long_total.load()),symbol.c_str());}
        for(const auto& site:detail::ParallelMappingLock::reader_sites())if(const auto* address=site.address.load())
            std::fprintf(out,"[service_counts] mapping_reader_site address=%p waits=%llu wait_ns=%llu\n",address,
                static_cast<unsigned long long>(site.locks.load()),static_cast<unsigned long long>(site.hold_ns.load()));}
    detail::stream_timing_dump(out);
    detail::worker_exception_dump(out);
    std::fprintf(out,"[service_counts] resolve_waits calls=%llu skipped=%llu changed=%llu full=%llu state=%llu\n",static_cast<unsigned long long>(resolve_wait_stats_.calls),
        static_cast<unsigned long long>(resolve_wait_stats_.skipped),static_cast<unsigned long long>(resolve_wait_stats_.changed),
        static_cast<unsigned long long>(resolve_wait_stats_.full),static_cast<unsigned long long>(resolve_wait_stats_.state));
    for(std::size_t reason=0;reason<detail::resolve_full_reasons().size();++reason)if(const auto count=detail::resolve_full_reasons()[reason])
        std::fprintf(out,"[service_counts] resolve_full reason=%zu count=%llu\n",reason,static_cast<unsigned long long>(count));
    if(out!=stderr){std::fclose(out);std::rename(path.c_str(),path.substr(0,path.size()-4).c_str());}
}
namespace detail {std::atomic<bool>& thread_busy_stop() noexcept;}
namespace detail {bool resident_address_parking() noexcept;}
void xmllite_forget(const void* owner); // windows_msxml.cpp
void guest_heap_holes_forget(const void* owner); // windows_runtime.cpp
WindowsServices::~WindowsServices(){
    cryptnet_cancel::clear(this);
    // 診斷取樣執行緒會讀下面要解構的表；開啟診斷時先讓它結束（它每毫秒檢查一次）。
    if(std::getenv("X64ARM_TRACE_THREAD_BUSY")){detail::thread_busy_stop().store(true,std::memory_order_release);std::this_thread::sleep_for(std::chrono::milliseconds(20));}
    service_callback::clear(this);xmllite_forget(this);guest_heap_holes_forget(this);if(service_counts_enabled_)dump_service_counts();report_guard_statistics();
    if(detail::api_ring_enabled()){
        // 診斷：全部執行緒最近的服務呼叫依時間合併；stack 是 rsp>>20，依此對回執行緒（見 SIGUSR2 傾印的 rsp）。
        const auto rows=detail::api_ring_all();const auto last=rows.empty()?0:rows.back().second[3];
        for(const auto& [key,item]:rows){const GuestAddress entry{item[0]&~(3ULL<<62)};const auto symbol=handles(entry)?std::string(name(entry)):std::string("?");
            std::fprintf(stderr,"[api_ring_exit] before_ms=%llu stack=%llx %s%s a0=%llx a1=%llx\n",static_cast<unsigned long long>(last-item[3]),
                static_cast<unsigned long long>(key),(item[0]>>63)?"w:":((item[0]>>62)&1U)?"c:":"",symbol.c_str(),static_cast<unsigned long long>(item[1]),static_cast<unsigned long long>(item[2]));}
    }while(!policy_sections_.empty())discard_policy_thread(policy_sections_.begin()->second.thread);release_url_cache();
    if(std::getenv("X64ARM_IO_WAIT_PROFILE"))std::fprintf(stderr,"[io_wait] guest_packets=%llu guest_timeouts=%llu immediate=%llu waits=%llu\n",
        static_cast<unsigned long long>(io_wait_stats_.packets),static_cast<unsigned long long>(io_wait_stats_.timeouts),
        static_cast<unsigned long long>(io_wait_stats_.immediate),static_cast<unsigned long long>(io_wait_stats_.waits));
}
namespace detail {
// 每幀輪詢的小型查詢：只讀寫本程序的宿主表、共享紀錄與參數緩衝區，不阻塞、不排程、不啟動回呼，不必全體靜止。
// SteamAPI 每幀都以「讀登錄取得 Steam 的程序代碼→OpenProcess→GetExitCodeProcess→關閉」確認 Steam 是否執行，
// 遊戲每秒約 200 組、每組 5～6 次服務原本每次全停。依物件狀態決定的資格見 resident_coordinated_service 的 local_query。
// X64ARM_LOCAL_QUERY_FAMILIES=<位元遮罩> 個別開啟（0 全關）：1 程序查詢、2 登錄讀取、4 語系、8 視窗／DPI、16 交換鏈描述、32 NT 檔案讀寫、
// 64 版本與錯誤模式、128 已載入模組的查找與參照、256 檔案屬性。
bool local_query_enabled(unsigned family) noexcept {
    static const unsigned mask=[] {
        const auto* plain=std::getenv("X64ARM_LOCAL_PLAIN_SERVICE");if(plain && std::string_view(plain)=="0")return 0U;
        const auto* value=std::getenv("X64ARM_LOCAL_QUERY_FAMILIES");return value?static_cast<unsigned>(std::strtoul(value,nullptr,0)):~0U;}();
    return (mask&family)!=0;
}
}
namespace {
// 診斷 X64ARM_TRACE_LOCAL_REFUSAL=1：協調者本地服務交回全體靜止路徑的服務與拒絕點（原始檔與行號、回呼續行代碼或例外文字），
// 依次數加倍時列出，用來找還有哪些輪詢落在全停。
void trace_local_refusal(std::string_view symbol,std::string_view where,unsigned line,unsigned detail) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_TRACE_LOCAL_REFUSAL");return value && std::string_view(value)=="1";}();
    if(!enabled)return;
    try{
        static std::mutex mutex;static std::map<std::string,std::uint64_t> counts;
        const auto slash=line?where.find_last_of('/'):std::string_view::npos;
        const auto key=std::string(symbol)+" "+std::string(slash==std::string_view::npos?where:where.substr(slash+1))+":"+std::to_string(line)+" detail="+std::to_string(detail);
        const std::lock_guard lock(mutex);
        if(counts.size()>=4096 && !counts.contains(key))return;
        const auto count=++counts[key];
        if(std::has_single_bit(count))std::fprintf(stderr,"local_refusal %s count=%llu\n",key.c_str(),static_cast<unsigned long long>(count));
    }catch(...){}
}
}
bool WindowsServices::local_regular_file(std::uint64_t handle) const {
    const auto found=files_.find(handle);
    return found!=files_.end() && found->second.native && !found->second.pipe && !found->second.serial && !found->second.hid &&
        !found->second.usb && !found->second.completion_port && !(found->second.metadata.attributes&0x10U);
}
bool WindowsServices::local_close_eligible(std::uint64_t handle) const {
    // 只改檔案表／等待物件表，不阻塞、不喚醒、不啟動回呼、不改映射（協調者本地服務持獨占映射鎖，worker 上讀寫這些表的服務持共用鎖）。
    // 一般磁碟檔案：沒有待處理 I/O（取消會完成要求並喚醒等待者）且沒有執行緒正在等待該 handle。X64ARM_LOCAL_FILE_OPEN=0 不收。
    // 本程序未具名的事件／號誌：沒有執行緒正在等待（關閉時要改掛保留參照）、執行緒池登記、等待完成封包或以它為完成事件的待處理 I/O；
    // 具名或跨程序物件留在完整路徑。X64ARM_LOCAL_SYNC_CLOSE=0 不收。
    static const bool local_file_open=[] {const auto* value=std::getenv("X64ARM_LOCAL_FILE_OPEN");return !value || std::string_view(value)!="0";}();
    static const bool local_sync_close=[] {const auto* value=std::getenv("X64ARM_LOCAL_SYNC_CLOSE");return !value || std::string_view(value)!="0";}();
    const auto waited=[&]{
        return any_live_thread([&](const auto& entry){
            return entry.second.status==ThreadStatus::Waiting && std::find(entry.second.wait.handles.begin(),entry.second.wait.handles.end(),handle)!=entry.second.wait.handles.end();});
    };
    if(files_.contains(handle)){
        if(!local_file_open || !local_regular_file(handle))return false;
        const bool pending=std::any_of(pending_file_io_.begin(),pending_file_io_.end(),[&](const auto& io){
            return !io.done && (io.handle==handle || (io.copy && io.source_handle==handle));});
        return !pending && !waited();
    }
    // 本程序未具名、非檔案的 section：view 自己持有內容參照，關閉只從表格移除，宿主資源由背景釋放（見 SectionReaper）。
    if(plain_mapping_handle(handle))return true;
    // 其他程序（或本程序）的程序 handle：關閉只移除 handle 表項目與共享紀錄的參照；子程序物件與偵錯器持有者留在完整路徑。
    if(detail::local_query_enabled(1) && plain_process_handle(handle))return !waited();
    const auto object=runtime_.wait_objects.find(handle);
    if(!local_sync_close || object==runtime_.wait_objects.end() || (object->second.kind!=WaitObject::Kind::Event && object->second.kind!=WaitObject::Kind::Semaphore) ||
       object->second.shared_event || !object->second.name.empty())return false;
    const bool pooled=std::any_of(registered_waits_.begin(),registered_waits_.end(),[&](const auto& entry){return entry.second.target==handle;}) ||
        std::any_of(wait_completion_packets_.begin(),wait_completion_packets_.end(),[&](const auto& entry){return entry.second.target==handle;});
    const bool pending=std::any_of(pending_file_io_.begin(),pending_file_io_.end(),[&](const auto& io){return !io.done && io.event==handle;});
    return !pooled && !pending && !waited();
}
bool WindowsServices::close_wait_object(std::uint64_t handle){
    const auto found=runtime_.wait_objects.find(handle);if(found==runtime_.wait_objects.end())return false;
    const auto mutex=found->second.kind==WaitObject::Kind::Mutex?found->second.mutex:0,identity=found->second.identity;
    // 關閉 handle 不使已進入的等待重新解析失效的 handle；以內部參照保留同一物件。
    std::uint64_t retained{};
    for(auto& [id,thread]:live_items()){
        (void)id;
        if(thread.status!=ThreadStatus::Waiting || (thread.wait.kind!=ThreadWaitKind::Objects && thread.wait.kind!=ThreadWaitKind::GuiInput))continue;
        for(auto& pending:thread.wait.handles)if(pending==handle){
            if(!retained){retained=runtime_.allocate_wait_handle();runtime_.wait_objects.emplace(retained,found->second);threads_.retained_wait_handles.push_back(retained);}
            pending=retained;
        }
    }
    for(auto it=registry_notifications_.begin();it!=registry_notifications_.end();){
        auto& watch=it->second;
        if(watch.filter!=cng_notify::persistent || watch.event!=handle){++it;continue;}
        const auto alias=std::find_if(runtime_.wait_objects.begin(),runtime_.wait_objects.end(),[&](const auto& item){
            return item.first!=handle && cng_notify::same_event(runtime_,found->second,item.second);
        });
        if(alias==runtime_.wait_objects.end()){it=registry_notifications_.erase(it);continue;}
        watch.event=alias->first;++it;
    }
    change_notifications_.erase(handle);runtime_.wait_objects.erase(found);runtime_.handle_flags.erase(handle);
    if(identity && !runtime_.wait_objects.identity_references(identity)){cancel_waitable_timer_apcs(identity);runtime_.wait_states.erase(identity);}
    if(mutex && !runtime_.wait_objects.mutex_references(mutex)){
        auto& object=runtime_.mutex_objects.at(mutex);
        if(object.shared && object.shared->owned()){object.shared->detach_handles();object.name.clear();}
        else runtime_.mutex_objects.erase(mutex);
    }
    return true;
}
namespace {
// X64ARM_TRACE_CLOCK=1：宿主時鐘模式下回報程序內時間曾超前硬體計數器（每程序一次）。
bool trace_clock() noexcept {
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_TRACE_CLOCK");return setting && *setting && std::string_view(setting)!="0";}();
    return enabled;
}
}
namespace detail {void trace_timestamp_site(const GuestState&,const GuestMemory&) noexcept;}
std::uint64_t WindowsServices::timestamp_counter(const GuestState& state,GuestMemory& memory){
    if(!runtime_.host_clock)return state.tsc;
    detail::trace_timestamp_site(state,memory);
    retired(memory,0);
    // 宿主時鐘模式的 TSC 依客體處理器身分的標稱頻率計數（宿主未公告標稱值時用最高頻率），與 CPUID 0x16 同源；
    // 兩者皆未知才沿用 100 ns 刻度。由同一宿主單調時鐘換算，跨執行緒與程序保持單調。
    const auto& identity=memory.processor_identity();const auto mhz=processor_timestamp_mhz(identity.base_mhz,identity.maximum_mhz);
    return static_cast<std::uint64_t>(static_cast<unsigned __int128>(runtime_.clock_ticks)*mhz/10U);
}
void WindowsServices::set_host_clock(GuestMemory& memory, bool enabled) {
    if (!initialized_) throw std::logic_error("時鐘模式需要已初始化的 Windows 服務");
    if (runtime_.host_clock == enabled) return;
    if (runtime_.clock_ticks || runtime_.machine_clock) throw std::logic_error("時鐘模式必須在客體開始執行前設定");
    runtime_.host_clock = enabled;
    // 唯讀映射只由宿主改寫，位址在程序存續期間不變；計數指令的時鐘由執行進度決定，不需要宿主時脈。
    shared_clock_page_.reset();
    if(enabled)if(const auto page=memory.readable_prefix(GuestAddress{windows_address_layout::shared_user_data},GuestMemory::guest_page_size);page.size()==GuestMemory::guest_page_size)
        shared_clock_page_=std::make_shared<detail::SharedClockPage>(const_cast<std::uint8_t*>(page.data()));
    if (enabled) {
        // 宿主 steady epoch 在各程序相同，父子 QPC／uptime 不可各自從零開始。
        const auto absolute = UINT64_C(116444736000000000) + static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::duration<std::int64_t,std::ratio<1,10000000>>>(std::chrono::system_clock::now().time_since_epoch()).count());
        runtime_.clock_ticks = detail::monotonic_ticks();
        runtime_.filetime_base = absolute - runtime_.clock_ticks;
        runtime_.process_creation_time=absolute;
        runtime_.process_creation_clock_ticks=runtime_.clock_ticks;
        if(const auto cpu=host_process_cpu_time()){runtime_.process_start_user=cpu->user;runtime_.process_start_kernel=cpu->kernel;}
    }
    runtime_.host_clock_pending = 0;
    retired(memory, 0);
}
void WindowsServices::prepare_machine_clock(){
    if(runtime_.machine_clock || !runtime_.network.external_io)return;
    const auto lifetime=runtime_.clock_ticks>=runtime_.process_creation_clock_ticks?runtime_.clock_ticks-runtime_.process_creation_clock_ticks:0;
    runtime_.machine_clock=MachineClock::open(mapping_session(),runtime_.host_clock,runtime_.clock_ticks,runtime_.local_system_filetime());
    if(runtime_.machine_clock){initialize_machine_time_zone();const auto time=runtime_.system_time_state();runtime_.clock_ticks=time.monotonic;
        runtime_.process_creation_time=lifetime>time.filetime?0:time.filetime-lifetime;runtime_.process_creation_clock_ticks=lifetime>time.monotonic?0:time.monotonic-lifetime;
        report_child_creation_time(runtime_.process_creation_time);}
}
void WindowsServices::retired(GuestMemory& memory, std::uint64_t instructions) {
    if (!initialized_) return;
    if(instructions){prepare_machine_clock();prepare_machine_shutdown();}
    if(runtime_.lowio_standard_dirty)refresh_crt_lowio(memory);
    if (runtime_.host_clock) {
        // 共享時間頁與排程使用同一個單調時鐘；API 入口與等待迴圈會立即同步。
        // 純運算每 4096 指令同步一次，避免每條客體指令都讀宿主時鐘。
        if (instructions && instructions < 4096 - runtime_.host_clock_pending) {
            runtime_.host_clock_pending += instructions;
            return;
        }
        runtime_.host_clock_pending = 0;
        // 宿主時鐘直接採用硬體計數器；程序內數值若曾被推前，不能延續成「先跳前再凍結」。
        const auto hardware=detail::monotonic_ticks();
        if(runtime_.clock_ticks>hardware+UINT64_C(1000000) && trace_clock()){
            static std::atomic<bool> reported{};
            if(!reported.exchange(true))std::fprintf(stderr,"host_clock_ahead pid=%d ahead_ms=%llu\n",static_cast<int>(::getpid()),static_cast<unsigned long long>((runtime_.clock_ticks-hardware)/10000));
        }
        runtime_.clock_ticks=hardware;
    } else runtime_.clock_ticks += instructions;
    // 一次快照同時提供單調與系統時間，避免 synchronize 後又重新同步。宿主時鐘已在上方讀過，快照直接沿用
    // （每個常駐服務收尾原本連讀三次硬體計數器，DQ3 讀檔後主執行緒約 10% 在讀時鐘）。
    const auto host_ticks=runtime_.clock_ticks;
    const auto time=runtime_.host_clock?runtime_.system_time_state_fresh():runtime_.system_time_state();runtime_.clock_ticks=time.monotonic;
    std::array<std::uint8_t, 24> times{};
    if constexpr (std::endian::native == std::endian::little) {
        // KSYSTEM_TIME 保留 LowPart、High1Time、High2Time 的原排列與每次更新。
        // 用完整 word 編碼，避免每條客體指令都產生 24 次單 byte store。
        const auto ticks = time.monotonic, absolute = time.filetime;
        const auto high_ticks = static_cast<std::uint32_t>(ticks >> 32);
        const auto high_absolute = static_cast<std::uint32_t>(absolute >> 32);
        const std::array words{static_cast<std::uint32_t>(ticks), high_ticks, high_ticks,
                               static_cast<std::uint32_t>(absolute), high_absolute, high_absolute};
        times = std::bit_cast<decltype(times)>(words);
    } else {
        const std::array values{time.monotonic, time.filetime};
        for (std::size_t item = 0; item < values.size(); ++item) {
            const auto value = values[item];
            for (unsigned byte = 0; byte < 8; ++byte) times[item * 12 + byte] = static_cast<std::uint8_t>(value >> (byte * 8));
            for (unsigned byte = 0; byte < 4; ++byte) times[item * 12 + 8 + byte] = static_cast<std::uint8_t>(value >> (32 + byte * 8));
        }
    }
    // 客體長時間純運算時由宿主執行緒補寫這頁（shared_clock_page.hpp）；兩邊依序寫入，時間不倒退。
    std::optional<detail::SharedClockPage::Hold> page_hold;
    if(shared_clock_page_){page_hold.emplace(shared_clock_page_->busy());if(!shared_clock_page_->record(host_ticks,time.monotonic,time.filetime))return;}
    memory.update_readonly(GuestAddress{0x7ffe0008}, times);
    // TickCount（KSYSTEM_TIME，0x320）與 TickCountLowDeprecated（0x000）以 15.625 ms 為一刻（TickCountMultiplier 0x0fa00000），
    // GetTickCount 的內嵌版本以 (TickCount×Multiplier)>>24 換算毫秒；刻度改變時才改寫。
    if(const auto tick=time.monotonic/X64ARM_KERNEL_TICK_INCREMENT;tick!=shared_user_tick_) {
        update_time_zone_page(memory,time.filetime);
        shared_user_tick_=tick;
        const auto low=static_cast<std::uint32_t>(tick),high=static_cast<std::uint32_t>(tick>>32);
        std::array<std::uint8_t,12> count{};
        for(unsigned i=0;i<4;++i){count[i]=static_cast<std::uint8_t>(low>>(i*8));count[4+i]=count[8+i]=static_cast<std::uint8_t>(high>>(i*8));}
        memory.update_readonly(GuestAddress{0x7ffe0320}, count);
        if(const auto kernel=runtime_.modules.find("ntoskrnl.exe");kernel!=runtime_.modules.end()){
            const auto image=runtime_.builtin_images.find(kernel->second);
            if(image!=runtime_.builtin_images.end()){
                const auto data=image->second.export_names.find("KeTickCount");
                if(data!=image->second.export_names.end())
                    memory.update_readonly(GuestAddress{kernel->second+image->second.export_ordinals.at(data->second)},count);
            }
        }
        memory.update_readonly(GuestAddress{0x7ffe0000}, std::span(count).first(4));
    }
}
// KUSER_SHARED_DATA（0x7ffe0000，唯讀）：Windows 每個程序都映射同一頁系統資料，內嵌的 GetTickCount、RtlGetNtVersionNumbers、
// IsProcessorFeaturePresent，以及 Steam、反作弊與防護層會直接讀取。版本、產品類型、處理器功能、XState、DEP、QPC 頻率、
// 處理器數量與時區沿用對應 API 的同一來源；時間欄位（InterruptTime、SystemTime、TickCount）由 retired 更新，客體純運算時由 shared_clock_page.hpp 補寫。
// QpcBypassEnabled 維持 0：客體沒有可直接讀取的 TSC 換算參數，QueryPerformanceCounter 一律經系統呼叫。
void WindowsServices::map_shared_user_data(GuestMemory& memory) {
    std::vector<std::uint8_t> page(GuestMemory::guest_page_size);
    const auto put=[&](std::size_t offset,unsigned bytes,std::uint64_t value){for(unsigned i=0;i<bytes;++i)page[offset+i]=static_cast<std::uint8_t>(value>>(i*8));};
    put(0x004,4,X64ARM_KERNEL_TICK_MULTIPLIER);                                   // TickCountMultiplier：15.625 ms×2^24
    put(0x02c,2,0x8664);put(0x02e,2,0x8664);                   // ImageNumberLow／High：AMD64（WoW64 程序看到的也是原生值）
    constexpr std::u16string_view system_root=u"C:\\Windows";
    for(std::size_t i=0;i<system_root.size();++i)put(0x030+i*2,2,system_root[i]);   // NtSystemRoot
    put(0x244,4,0x200000);                                      // LargePageMinimum
    put(0x260,4,windows_version_build);                         // NtBuildNumber
    put(X64ARM_SHARED_SUITE_MASK-0x7ffe0000,4,windows_suite_mask);
    put(X64ARM_SHARED_PRODUCT_TYPE-0x7ffe0000,4,windows_product_type);page[0x268]=1;                               // NtProductType＝NtProductWinNt（與 RtlGetVersion 的工作站相同）、ProductTypeIsValid
    put(0x26a,2,9);                                             // NativeProcessorArchitecture＝PROCESSOR_ARCHITECTURE_AMD64
    put(0x26c,4,windows_version_major);put(0x270,4,windows_version_minor);
    for(unsigned index=0;index<64;++index)page[0x274+index]=windows_processor_feature(index,x86_)?1:0;   // 與 IsProcessorFeaturePresent 相同
    put(0x2b4,4,0x7ffeffff);put(0x2b8,4,0x80000000);           // Reserved1／Reserved3：32 位元使用者位址上限與系統範圍起點
    page[0x2d5]=1;                                              // MitigationPolicies：NX 恆開（GetSystemDEPPolicy＝AlwaysOn）
    put(0x2d8,4,1);                                             // ActiveConsoleId
    std::uint64_t physical=memory.limit();
    if(const auto snapshot=native_system_performance();!snapshot.error && snapshot.pages[3] && snapshot.pages[9])physical=snapshot.pages[3]*snapshot.pages[9];
    put(0x2e8,4,std::min<std::uint64_t>(physical/4096,UINT32_MAX));   // NumberOfPhysicalPages（4 KiB 頁）
    put(0x2f8,8,0xc3);                                          // TestRetInstruction
    put(0x300,8,10000000);                                      // QpcFrequency：與 QueryPerformanceFrequency 相同
    std::random_device random;put(0x330,4,random()|1U);         // Cookie
    put(0x3c0,4,std::max(1U,runtime_.processor_count));page[0x3c4]=1;   // ActiveProcessorCount、ActiveGroupCount
    // XSTATE_CONFIGURATION（0x3d8）：與 GetEnabledXStateFeatures、XSAVE 配置相同（x87、SSE、AVX 高半部）。
    constexpr std::size_t xstate=0x3d8;
    put(xstate,8,virtual_xstate_mask);put(xstate+0x10,4,virtual_xsave_bytes);
    const std::array<std::pair<std::uint32_t,std::uint32_t>,3> features{{{0,160},{160,256},{virtual_ymm_offset,virtual_ymm_bytes}}};
    for(std::size_t i=0;i<features.size();++i){put(xstate+0x18+i*8,4,features[i].first);put(xstate+0x1c+i*8,4,features[i].second);put(xstate+0x22c+i*4,4,features[i].second);}
    put(xstate+0x228,4,virtual_xsave_bytes);                    // AllFeatureSize
    put(xstate+0x340,4,virtual_xsave_bytes);                    // AllNonLargeFeatureSize
    memory.map(GuestAddress{windows_address_layout::shared_user_data},page.size(),permission(Access::Read),page);
    shared_user_tick_=UINT64_MAX;
    // 程序堆積的開頭頁：與 Windows 相同，handle 指向可讀寫的 heap 結構（程序堆積為可成長、非私有）。
    memory.map(GuestAddress{process_heap},GuestMemory::guest_page_size,permission(Access::Read)|permission(Access::Write),std::vector<std::uint8_t>(GuestMemory::guest_page_size));
    write_heap_header(memory,process_heap,2);
}
// Windows 10 的 HEAP 開頭欄位：SegmentSignature 0xffeeffee、SegmentFlags（可成長時為 HEAP_GROWABLE）、
// Flags 與 ForceFlags（沒有偵錯旗標時為 0）。x64 位移 0x10／0x14／0x70／0x74，x86 為 0x08／0x0c／0x40／0x44。
bool WindowsServices::heap_block_belongs(std::uint64_t pointer,std::uint64_t heap) const {
    const auto owner=runtime_.heap_owners.find(pointer);return owner==runtime_.heap_owners.end()?heap==process_heap:owner->second==heap;
}
std::vector<std::pair<std::uint64_t,std::uint64_t>> WindowsServices::heap_blocks(GuestMemory& memory,std::uint64_t heap){
    std::vector<std::pair<std::uint64_t,std::uint64_t>> blocks;
    for(const auto& [address,size]:allocations_)if(heap_block_belongs(address,heap))blocks.emplace_back(address,static_cast<std::uint64_t>(size));
    if(guest_heap_chunked_ || (guest_heap_base_ && (heap==process_heap || guest_private_heaps_.contains(heap)))){
        const auto& guest=guest_heap_allocated_blocks(memory,heap);
        const auto middle=blocks.size();blocks.insert(blocks.end(),guest.begin(),guest.end());
        std::inplace_merge(blocks.begin(),blocks.begin()+static_cast<std::ptrdiff_t>(middle),blocks.end());
    }
    return blocks;
}
void WindowsServices::write_heap_header(GuestMemory& memory,std::uint64_t address,std::uint32_t flags){
    const std::uint64_t signature=detail::guest_heap_layout::segment_signature_offset(x86_),segment=x86_?0x0c:0x14,heap_flags=x86_?0x40:0x70,force=x86_?0x44:0x74;
    memory.store(GuestAddress{address+signature},32,detail::guest_heap_layout::segment_signature);memory.store(GuestAddress{address+segment},32,flags&2U);
    memory.store(GuestAddress{address+heap_flags},32,flags);memory.store(GuestAddress{address+force},32,0);
}
void WindowsServices::set_standard_input(std::span<const std::uint8_t> bytes) {
    if (bytes.size() > output_limit) throw std::invalid_argument("stdin 快照超過 16 MiB 上限");
    runtime_.standard_input = CrtFile{std::vector<std::uint8_t>(bytes.begin(), bytes.end()), 0, false, false};
    runtime_.standard_input.standard_handle=0x100;
    runtime_.lowio_standard_dirty=true;
}
namespace {
struct Service { std::string_view name; unsigned arguments;std::uint32_t wide_arguments{}; };
constexpr std::array services{
    Service{"OutputDebugStringA",1},Service{"OutputDebugStringW",1},Service{"CreatePipe", 4}, Service{"GetStdHandle", 1}, Service{"WriteFile", 5}, Service{"ReadFileEx",5}, Service{"WriteFileEx",5}, Service{"ExitProcess", 1},
    Service{"GetLastError", 0}, Service{"SetLastError", 1}, Service{"GetCommandLineW", 0},
    Service{"HeapSetInformation",4}, Service{"HeapQueryInformation",5}, Service{"HeapLock",1}, Service{"HeapUnlock",1}, Service{"HeapCreate",3}, Service{"HeapDestroy",1}, Service{"HeapValidate",3}, Service{"GetProcessHeap", 0}, Service{"HeapReAlloc", 4}, Service{"HeapAlloc", 3}, Service{"HeapFree", 3}, Service{"HeapSize", 3},
    Service{"CreateFileW", 7}, Service{"CreateFileA", 7}, Service{"CreateFile2",5}, Service{"ReadFile", 5}, Service{"CloseHandle", 1},
    Service{"GetFileSizeEx", 2}, Service{"SetFilePointerEx", 4,1U<<1}, Service{"GetProcessHeaps",2}, Service{"HeapWalk",2}
};
// 診斷：X64ARM_TRACE_HEAP_PATHS=1 時每秒輸出 process heap 小物件與一般 heap 兩條路徑的次數及耗時。
struct HeapPathStats {
    std::uint64_t guest_alloc{},guest_alloc_ns{},general_alloc{},general_alloc_ns{},guest_free{},guest_free_ns{},
        general_free{},general_free_ns{},general_large_free{},other{},other_ns{},skip_heap{},skip_locked{},skip_flags{},skip_full{},last_heap{},last_flags{};
    std::chrono::steady_clock::time_point next{};
};
bool trace_heap_paths(){static const bool enabled=std::getenv("X64ARM_TRACE_HEAP_PATHS")!=nullptr;return enabled;}
// 可成長私有 heap 改用級距配置區（x86 散置 chunk；x64 取自 malloc 共用的連續保留區，chunk 標頭記擁有者，x64 客體常式只收
// 擁有者為 0 的 process heap 區塊）；X64ARM_GUEST_HEAP_PRIVATE=0 停用，恢復一般 heap（同成品對照用）。
bool guest_heap_private_requested(){
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_GUEST_HEAP_PRIVATE");return !setting || std::string_view(setting)!="0";}();
    return enabled;
}
HeapPathStats heap_path_stats;
// 同一診斷另記送到原服務的 HeapAlloc／HeapFree 鍵值分佈：位元 0 操作（0 配置／1 釋放）、1～2 heap 種類（0 程序／1 已啟用級距的私有／
// 2 尚未啟用的私有／3 無效）、3～10 旗標、11～13 大小級距（≤1 KiB／≤4 KiB／≤64 KiB／更大／未知）、14 該級距串列為空；另記呼叫端返回位址。
// 大於 64 KiB 的另記精確大小（位元 0 操作、1～2 heap 種類、3 起為位元組數），判斷大區塊能否依大小重用。
std::unordered_map<std::uint64_t,std::uint64_t> heap_path_keys,heap_path_callers,heap_path_large;
void report_heap_path_keys(){
    const auto top=[](const std::unordered_map<std::uint64_t,std::uint64_t>& table,std::size_t count){
        std::vector<std::pair<std::uint64_t,std::uint64_t>> rows(table.begin(),table.end());
        std::sort(rows.begin(),rows.end(),[](const auto& a,const auto& b){return a.second>b.second;});
        if(rows.size()>count)rows.resize(count);
        return rows;
    };
    static constexpr const char* kinds[]{"process","private","private-cold","invalid"};
    static constexpr const char* sizes[]{"1K","4K","64K","large","unknown","?","?","?"};
    for(const auto& [key,calls]:top(heap_path_keys,10))
        std::fprintf(stderr,"heap_key op=%s heap=%s flags=%#llx size<=%s empty=%u calls=%llu\n",key&1U?"free":"alloc",kinds[(key>>1)&3U],
            static_cast<unsigned long long>((key>>3)&0xffU),sizes[(key>>11)&7U],static_cast<unsigned>((key>>14)&1U),static_cast<unsigned long long>(calls));
    for(const auto& [caller,calls]:top(heap_path_callers,8))
        std::fprintf(stderr,"heap_caller op=%s return=%#llx calls=%llu\n",caller>>63?"free":"alloc",static_cast<unsigned long long>(caller&~(UINT64_C(1)<<63)),
            static_cast<unsigned long long>(calls));
    for(const auto& [key,calls]:top(heap_path_large,12))
        std::fprintf(stderr,"heap_large op=%s heap=%s size=%llu calls=%llu\n",key&1U?"free":"alloc",kinds[(key>>1)&3U],
            static_cast<unsigned long long>(key>>3),static_cast<unsigned long long>(calls));
    heap_path_keys.clear();heap_path_callers.clear();heap_path_large.clear();
}
void report_heap_paths(std::uint32_t pid,std::size_t objects){
    auto& s=heap_path_stats;const auto now=std::chrono::steady_clock::now();
    if(now<s.next)return;
    if(s.next!=std::chrono::steady_clock::time_point{}){
        report_heap_path_keys();
        const auto unix_us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        std::fprintf(stderr,"heap_paths pid=%u unix_us=%lld guest_alloc=%llu/%llu general_alloc=%llu/%llu guest_free=%llu/%llu general_free=%llu/%llu large_free=%llu other=%llu/%llu objects=%zu skip_heap=%llu skip_locked=%llu skip_flags=%llu skip_full=%llu last_heap=0x%llx last_flags=0x%llx process_heap=0x%llx\n",
            pid,static_cast<long long>(unix_us),
            static_cast<unsigned long long>(s.guest_alloc),static_cast<unsigned long long>(s.guest_alloc_ns/1000),
            static_cast<unsigned long long>(s.general_alloc),static_cast<unsigned long long>(s.general_alloc_ns/1000),
            static_cast<unsigned long long>(s.guest_free),static_cast<unsigned long long>(s.guest_free_ns/1000),
            static_cast<unsigned long long>(s.general_free),static_cast<unsigned long long>(s.general_free_ns/1000),
            static_cast<unsigned long long>(s.general_large_free),static_cast<unsigned long long>(s.other),static_cast<unsigned long long>(s.other_ns/1000),objects,
            static_cast<unsigned long long>(s.skip_heap),static_cast<unsigned long long>(s.skip_locked),static_cast<unsigned long long>(s.skip_flags),
            static_cast<unsigned long long>(s.skip_full),static_cast<unsigned long long>(s.last_heap),static_cast<unsigned long long>(s.last_flags),
            static_cast<unsigned long long>(WindowsServices::process_heap));
    }
    s=HeapPathStats{};s.next=now+std::chrono::seconds(1);
}
}
bool WindowsServices::dispatch_system_call(GuestState& state,GuestMemory& memory){
    return dispatch_system_call(state,memory,SystemCallEntry::Syscall);
}

namespace {
// 客體端小型 CRT 常式（Windows x64 ABI，RAX 回傳；只使用 volatile 暫存器，不動 RSP）。
// 每個匯入一段（128-byte 對齊），末尾 8 bytes 為原 CRT 服務 stub 的絕對位址。超過客體處理範圍時
// RCX/RDX/R8 與 RSP 均未改動，經 `jmp [rip+slot]` 尾跳回服務，沿用宿主實作、上限與故障契約。
//   memcpy/memmove/RtlMoveMemory：長度 ≤上限（見 crt_limit）；不重疊或目的在來源之前時 16-byte 區塊先讀後寫前向、尾端逐位元組；
//     目的落在來源範圍內（需反向的重疊）交回服務。讀寫只觸及 [位址, 位址+長度)。
//   memset：長度 ≤上限，16-byte 區塊填值，再 8-byte、尾端逐位元組。memcmp（現行為 0x600 段，0x280 段為舊版、不再登錄）：長度 ≤0x2000
//     先依序觸碰左、右範圍每一頁（與宿主相同的故障順序）再以 8-byte 比較，回傳第一個不同 byte 的差（32-bit，零擴展）。
//   strlen：逐 byte 到 8-byte 對齊後以對齊字組找 NUL（不跨頁、不設長度上限，與原生相同，不再交回服務）。strcmp：64 bytes 內出現差異或 NUL，依序先讀左再讀右。
//   strncmp：長度 >1 MiB 交宿主（宿主拒絕）；否則同 strcmp，最多 64 bytes 且不超過長度。
//   strchr：先在 64 bytes 內確定字串長度（宿主同樣先讀完整字串），再搜尋；字元 0 回傳結尾。
//   strcpy：先在 64 bytes 內確定來源長度，再複製含 NUL 的 len+1 bytes，重疊時方向同 memmove。
// 原始碼見 bench/jpeg-resident-services-2026-10-15/guest-crt-routines.s；前五段（0x000～0x280）的現行版本見 guest-crt-blocks.s。
constexpr std::array<std::uint8_t,0x6c0> guest_crt_code{
    0x48,0x89,0xc8,0x49,0x81,0xf8,0x00,0x04,0x00,0x00,0x77,0x3d,0x49,0x89,0xc9,0x49,
    0x29,0xd1,0x4d,0x39,0xc1,0x72,0x32,0x49,0x83,0xf8,0x10,0x72,0x14,0x0f,0x10,0x02,
    0x0f,0x11,0x01,0x48,0x83,0xc2,0x10,0x48,0x83,0xc1,0x10,0x49,0x83,0xe8,0x10,0xeb,
    0xe6,0x4d,0x85,0xc0,0x74,0x12,0x44,0x0f,0xb6,0x12,0x44,0x88,0x11,0x48,0xff,0xc2,
    0x48,0xff,0xc1,0x49,0xff,0xc8,0xeb,0xe9,0xc3,0xff,0x25,0x01,0x00,0x00,0x00,0x90,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,
    0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,
    0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,
    0x48,0x89,0xc8,0x49,0x81,0xf8,0x00,0x04,0x00,0x00,0x77,0x3d,0x49,0x89,0xc9,0x49,
    0x29,0xd1,0x4d,0x39,0xc1,0x72,0x32,0x49,0x83,0xf8,0x10,0x72,0x14,0x0f,0x10,0x02,
    0x0f,0x11,0x01,0x48,0x83,0xc2,0x10,0x48,0x83,0xc1,0x10,0x49,0x83,0xe8,0x10,0xeb,
    0xe6,0x4d,0x85,0xc0,0x74,0x12,0x44,0x0f,0xb6,0x12,0x44,0x88,0x11,0x48,0xff,0xc2,
    0x48,0xff,0xc1,0x49,0xff,0xc8,0xeb,0xe9,0xc3,0xff,0x25,0x01,0x00,0x00,0x00,0x90,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,
    0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,
    0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,
    0x48,0x89,0xc8,0x49,0x81,0xf8,0x00,0x04,0x00,0x00,0x77,0x3d,0x49,0x89,0xc9,0x49,
    0x29,0xd1,0x4d,0x39,0xc1,0x72,0x32,0x49,0x83,0xf8,0x10,0x72,0x14,0x0f,0x10,0x02,
    0x0f,0x11,0x01,0x48,0x83,0xc2,0x10,0x48,0x83,0xc1,0x10,0x49,0x83,0xe8,0x10,0xeb,
    0xe6,0x4d,0x85,0xc0,0x74,0x12,0x44,0x0f,0xb6,0x12,0x44,0x88,0x11,0x48,0xff,0xc2,
    0x48,0xff,0xc1,0x49,0xff,0xc8,0xeb,0xe9,0xc3,0xff,0x25,0x01,0x00,0x00,0x00,0x90,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,
    0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,
    0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,
    0x48,0x89,0xc8,0x49,0x81,0xf8,0x00,0x04,0x00,0x00,0x77,0x3d,0x49,0x89,0xc9,0x49,
    0x29,0xd1,0x4d,0x39,0xc1,0x72,0x32,0x49,0x83,0xf8,0x10,0x72,0x14,0x0f,0x10,0x02,
    0x0f,0x11,0x01,0x48,0x83,0xc2,0x10,0x48,0x83,0xc1,0x10,0x49,0x83,0xe8,0x10,0xeb,
    0xe6,0x4d,0x85,0xc0,0x74,0x12,0x44,0x0f,0xb6,0x12,0x44,0x88,0x11,0x48,0xff,0xc2,
    0x48,0xff,0xc1,0x49,0xff,0xc8,0xeb,0xe9,0xc3,0xff,0x25,0x01,0x00,0x00,0x00,0x90,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,
    0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,
    0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,
    0x48,0x89,0xc8,0x49,0x81,0xf8,0x00,0x04,0x00,0x00,0x77,0x54,0x44,0x0f,0xb6,0xca,
    0x49,0xba,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x4d,0x0f,0xaf,0xca,0x49,0x83,
    0xf8,0x10,0x72,0x1a,0x66,0x49,0x0f,0x6e,0xc1,0x66,0x0f,0x6c,0xc0,0x0f,0x11,0x01,
    0x48,0x83,0xc1,0x10,0x49,0x83,0xe8,0x10,0x49,0x83,0xf8,0x10,0x73,0xef,0x49,0x83,
    0xf8,0x08,0x72,0x0b,0x4c,0x89,0x09,0x48,0x83,0xc1,0x08,0x49,0x83,0xe8,0x08,0x4d,
    0x85,0xc0,0x74,0x0b,0x44,0x88,0x09,0x48,0xff,0xc1,0x49,0xff,0xc8,0xeb,0xf0,0xc3,
    0xff,0x25,0x02,0x00,0x00,0x00,0x66,0x90,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,
    0x49,0x83,0xf8,0x10,0x77,0x42,0x31,0xc0,0x4d,0x85,0xc0,0x74,0x3a,0x45,0x31,0xc9,
    0x46,0x0f,0xb6,0x14,0x09,0x49,0xff,0xc1,0x4d,0x39,0xc1,0x72,0xf3,0x45,0x31,0xc9,
    0x46,0x0f,0xb6,0x14,0x0a,0x49,0xff,0xc1,0x4d,0x39,0xc1,0x72,0xf3,0x45,0x31,0xc9,
    0x42,0x0f,0xb6,0x04,0x09,0x46,0x0f,0xb6,0x14,0x0a,0x44,0x29,0xd0,0x75,0x08,0x49,
    0xff,0xc1,0x4d,0x39,0xc1,0x72,0xe9,0xc3,0xff,0x25,0x02,0x00,0x00,0x00,0x66,0x90,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,
    0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,
    0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,
    0x48,0x89,0xc8,0xa8,0x07,0x74,0x0a,0x80,0x38,0x00,0x74,0x3e,0x48,0xff,0xc0,0xeb,
    0xf2,0x49,0xb8,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x49,0xb9,0x80,0x80,0x80,
    0x80,0x80,0x80,0x80,0x80,0x48,0x8b,0x10,0x49,0x89,0xd2,0x4d,0x29,0xc2,0x48,0xf7,
    0xd2,0x49,0x21,0xd2,0x4d,0x21,0xca,0x75,0x06,0x48,0x83,0xc0,0x08,0xeb,0xe6,0x4d,
    0x0f,0xbc,0xd2,0x49,0xc1,0xea,0x03,0x4c,0x01,0xd0,0x48,0x29,0xc8,0xc3,0xff,0x25,
    0x24,0x00,0x00,0x00,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,
    0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,
    0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x45,0x31,0xc9,0x42,0x0f,0xb6,0x04,0x09,0x46,0x0f,0xb6,0x14,0x0a,0x44,0x29,0xd0,
    0x75,0x10,0x45,0x85,0xd2,0x74,0x0b,0x49,0xff,0xc1,0x49,0x83,0xf9,0x40,0x72,0xe3,
    0xeb,0x01,0xc3,0xff,0x25,0x07,0x00,0x00,0x00,0x0f,0x1f,0x80,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,
    0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,
    0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,
    0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,
    0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x90,
    0x49,0x81,0xf8,0x00,0x00,0x10,0x00,0x77,0x2a,0x45,0x31,0xc9,0x31,0xc0,0x4d,0x39,
    0xc1,0x73,0x1f,0x49,0x83,0xf9,0x40,0x73,0x1a,0x42,0x0f,0xb6,0x04,0x09,0x46,0x0f,
    0xb6,0x14,0x0a,0x44,0x29,0xd0,0x75,0x0a,0x45,0x85,0xd2,0x74,0x05,0x49,0xff,0xc1,
    0xeb,0xda,0xc3,0xff,0x25,0x07,0x00,0x00,0x00,0x0f,0x1f,0x80,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,
    0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,
    0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,
    0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x0f,0x1f,0x44,0x00,0x00,
    0x31,0xc0,0x80,0x3c,0x01,0x00,0x74,0x0b,0x48,0xff,0xc0,0x48,0x83,0xf8,0x40,0x72,
    0xf1,0xeb,0x28,0x44,0x0f,0xb6,0xca,0x45,0x85,0xc9,0x74,0x18,0x45,0x31,0xd2,0x49,
    0x39,0xc2,0x73,0x14,0x46,0x38,0x0c,0x11,0x74,0x05,0x49,0xff,0xc2,0xeb,0xf0,0x4a,
    0x8d,0x04,0x11,0xc3,0x48,0x01,0xc8,0xc3,0x31,0xc0,0xc3,0xff,0x25,0x07,0x00,0x00,
    0x00,0x0f,0x1f,0x80,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,
    0x00,0x00,0x00,0x00,0x66,0x2e,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x66,0x2e,
    0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,0x0f,0x1f,0x84,0x00,0x00,0x00,0x00,0x00,
    0x45,0x31,0xc9,0x42,0x80,0x3c,0x0a,0x00,0x74,0x0b,0x49,0xff,0xc1,0x49,0x83,0xf9,
    0x40,0x72,0xf0,0xeb,0x35,0x48,0x89,0xc8,0x49,0xff,0xc1,0x49,0x89,0xca,0x49,0x29,
    0xd2,0x4d,0x39,0xca,0x72,0x13,0x44,0x0f,0xb6,0x1a,0x44,0x88,0x19,0x48,0xff,0xc2,
    0x48,0xff,0xc1,0x49,0xff,0xc9,0x75,0xee,0xc3,0x46,0x0f,0xb6,0x5c,0x0a,0xff,0x46,
    0x88,0x5c,0x09,0xff,0x49,0xff,0xc9,0x75,0xf0,0xc3,0xff,0x25,0x00,0x00,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    // _isnan／_finite（0x580、0x5c0）：只看 XMM0 的位元，不改 XMM0；movq rax,xmm0; btr rax,63; movabs rdx,0x7ff0000000000000; cmp rax,rdx; seta／setb al; movzx eax,al; ret。
    0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,
    0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,
    0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0x66,0x48,0x0f,0x7e,0xc0,0x48,0x0f,0xba,
    0xf0,0x3f,0x48,0xba,0x00,0x00,0x00,0x00,0x00,0x00,0xf0,0x7f,0x48,0x39,0xd0,0x0f,
    0x97,0xc0,0x0f,0xb6,0xc0,0xc3,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,
    0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x66,0x48,0x0f,0x7e,0xc0,0x48,0x0f,0xba,
    0xf0,0x3f,0x48,0xba,0x00,0x00,0x00,0x00,0x00,0x00,0xf0,0x7f,0x48,0x39,0xd0,0x0f,
    0x92,0xc0,0x0f,0xb6,0xc0,0xc3,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,
    0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,
    // memcmp（0x600，slot 0x6b8）：長度 ≤0x2000 在客體處理（原 0x280 版本只到 16 位元組，Forza Horizon 6 載入時每秒數萬次較長的比較都退回服務）。
    // 先依序觸碰左範圍每一頁、再觸碰右範圍每一頁（與宿主先讀完整左、右範圍相同的故障順序），再以 8 位元組比較，
    // 第一個不同的 8 位元組以 XOR＋BSF 找出最低位址的不同 byte，回傳兩 byte 的差；尾端逐位元組。只用 RAX、R9～R11。
    0x49,0x81,0xf8,0x00,0x20,0x00,0x00,0x0f,0x87,0x9f,0x00,0x00,0x00,0x31,0xc0,0x4d,
    0x85,0xc0,0x74,0x7c,0x49,0x89,0xc9,0x4e,0x8d,0x14,0x01,0x45,0x0f,0xb6,0x19,0x49,
    0x81,0xe1,0x00,0xf0,0xff,0xff,0x49,0x81,0xc1,0x00,0x10,0x00,0x00,0x4d,0x39,0xd1,
    0x72,0xe9,0x49,0x89,0xd1,0x4e,0x8d,0x14,0x02,0x45,0x0f,0xb6,0x19,0x49,0x81,0xe1,
    0x00,0xf0,0xff,0xff,0x49,0x81,0xc1,0x00,0x10,0x00,0x00,0x4d,0x39,0xd1,0x72,0xe9,
    0x45,0x31,0xc9,0x4d,0x89,0xc2,0x49,0x83,0xe2,0xf8,0x74,0x16,0x4a,0x8b,0x04,0x09,
    0x4e,0x8b,0x1c,0x0a,0x4c,0x39,0xd8,0x75,0x28,0x49,0x83,0xc1,0x08,0x4d,0x39,0xd1,
    0x72,0xea,0x4d,0x39,0xc1,0x73,0x17,0x42,0x0f,0xb6,0x04,0x09,0x46,0x0f,0xb6,0x1c,
    0x0a,0x44,0x29,0xd8,0x75,0x0a,0x49,0xff,0xc1,0x4d,0x39,0xc1,0x72,0xe9,0x31,0xc0,
    0xc3,0x4c,0x31,0xd8,0x48,0x0f,0xbc,0xc0,0xc1,0xe8,0x03,0x49,0x01,0xc1,0x42,0x0f,
    0xb6,0x04,0x09,0x46,0x0f,0xb6,0x1c,0x0a,0x44,0x29,0xd8,0xc3,0xff,0x25,0x06,0x00,
    0x00,0x00,0x66,0x0f,0x1f,0x44,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00
};
struct GuestMemoryRoutine {std::string_view family,symbol;unsigned entry,slot;};
constexpr std::array guest_memory_routines{
    GuestMemoryRoutine{"crt","memcpy",0x000,0x050},
    GuestMemoryRoutine{"crt","memmove",0x080,0x0d0},
    GuestMemoryRoutine{"kernel32.dll","RtlMoveMemory",0x100,0x150},
    GuestMemoryRoutine{"ntdll.dll","RtlMoveMemory",0x180,0x1d0},
    GuestMemoryRoutine{"crt","memset",0x200,0x268},
    GuestMemoryRoutine{"crt","memcmp",0x600,0x6b8},
    GuestMemoryRoutine{"crt","strlen",0x300,0x378},
    GuestMemoryRoutine{"crt","strcmp",0x380,0x3b0},
    GuestMemoryRoutine{"crt","strncmp",0x400,0x440},
    GuestMemoryRoutine{"crt","strchr",0x480,0x4c8},
    GuestMemoryRoutine{"crt","strcpy",0x500,0x550},
    GuestMemoryRoutine{"crt","_isnan",0x580,0x5b8},
    GuestMemoryRoutine{"crt","_finite",0x5c0,0x5f8}};
// callbacks 預留 gateway 範圍內、第一頁之外的獨立唯讀可執行頁。
constexpr std::uint64_t propsys_bag_base(bool x86){
    constexpr std::size_t slot=58;
    static_assert(slot<windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(x86?ExecutionMode::X86:ExecutionMode::X64,slot);
}
constexpr std::uint64_t bluetooth_sdp_base(bool x86){
    constexpr std::size_t slot=59;
    static_assert(slot<windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(x86?ExecutionMode::X86:ExecutionMode::X64,slot);
}
constexpr std::uint64_t propsys_memstore_base(bool x86){
    constexpr std::size_t slot=60;
    static_assert(slot<windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(x86?ExecutionMode::X86:ExecutionMode::X64,slot);
}
constexpr std::uint64_t propsys_scalar_base(bool x86){
    constexpr std::size_t slot=33;
    static_assert(slot<windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(x86?ExecutionMode::X86:ExecutionMode::X64,slot);
}
constexpr std::uint64_t adsi_enumerator_base(bool x86){
    constexpr std::size_t slot=55;
    static_assert(slot<windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(x86?ExecutionMode::X86:ExecutionMode::X64,slot);
}
constexpr std::uint64_t apphelp_sdb_base(bool x86){
    constexpr std::size_t slot=61;
    static_assert(slot<windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(x86?ExecutionMode::X86:ExecutionMode::X64,slot);
}
constexpr std::uint64_t comctl_array_offset=0xf0000;
static_assert(mf_image::image_offset+windows_address_layout::module_stride<=comctl_array_offset);
static_assert(comctl_array_offset+windows_address_layout::module_stride<=windows_address_layout::gateway_capacity);
constexpr std::uint64_t vcomp_image_offset=0x30000;
constexpr std::uint64_t d3dx_thread_pump_offset=0x40000;
constexpr std::uint64_t hid_arrays_offset=0x50000;
constexpr std::uint64_t usb_descriptors_offset=0x60000;
constexpr std::uint64_t icu_character_offset=0x70000;
constexpr std::array<std::string_view,4> d3dx_guest_families{"d3dx9_43.dll","d3dx10_43.dll","d3dx11_42.dll","d3dx11_43.dll"};
constexpr std::array<std::string_view,12> d3dx_guest_exports{
    "D3DXValidPatchMesh","D3DXSHPRTCompSuperCluster","D3DXSHPRTCompSplitMeshSC",
    "D3DX10CreateThreadPump","D3DX10CreateAsyncCompilerProcessor","D3DX10CreateAsyncShaderPreprocessProcessor",
    "D3DX10CreateAsyncEffectCreateProcessor","D3DX10CreateAsyncEffectPoolCreateProcessor",
    "D3DX10CreateSkinInfo",
    "D3DX11CreateThreadPump","D3DX11CreateAsyncCompilerProcessor","D3DX11CreateAsyncShaderPreprocessProcessor",
};
constexpr bool d3dx_guest_export(std::string_view family,std::string_view symbol){
    if(std::ranges::find(d3dx_guest_exports,symbol)==d3dx_guest_exports.end())return false;
    if(symbol.starts_with("D3DX10"))return family=="d3dx10_43.dll";
    if(symbol.starts_with("D3DX11"))return family=="d3dx11_42.dll" || family=="d3dx11_43.dll";
    return family=="d3dx9_43.dll";
}
constexpr std::uint64_t guest_memory_page_offset=0x80000;
constexpr std::uint64_t guest_scalar_math_page_offset=0x81000;
constexpr std::size_t rtl_integer_slot=27;
static_assert(rtl_integer_slot<windows_address_layout::private_code_slots);
constexpr auto rtl_integer_base=windows_address_layout::private_code_address(ExecutionMode::X86,rtl_integer_slot);
constexpr bool prefix_table_routine(std::string_view name){
    return name=="PfxInitialize" || name=="RtlInitializeUnicodePrefix" || name=="RtlNextUnicodePrefix";
}
constexpr bool generic_table_query(std::string_view name){
    return name=="RtlIsGenericTableEmpty" || name=="RtlIsGenericTableEmptyAvl" ||
           name=="RtlNumberGenericTableElements" || name=="RtlNumberGenericTableElementsAvl";
}
constexpr std::string_view security_thread_family(std::string_view symbol){
    if(symbol=="MakeAbsoluteSD2" || symbol=="SetAclInformation")return "advapi32.dll";
    if(symbol=="RtlSelfRelativeToAbsoluteSD2" || symbol=="RtlSetInformationAcl")return "ntdll.dll";
    return {};
}
constexpr bool nt_time_conversion(std::string_view symbol){
    return symbol=="RtlLocalTimeToSystemTime" || symbol=="RtlSystemTimeToLocalTime";
}
constexpr bool desktop_dpi_query(std::string_view symbol){
    return symbol=="GetDpiForSystem" || symbol=="GetScaleFactorForDevice" || symbol=="GetDpiForShellUIComponent";
}
// Win64 CRT 的純讀取／純計算入口與客體常式名稱。常式名稱不同於匯出名稱，避免被當成其他 DLL 的匯出。
struct ResidentCrtRoutine {std::string_view service,routine;};
constexpr std::array resident_crt_routines{
    ResidentCrtRoutine{"modf","CrtModf"},ResidentCrtRoutine{"modff","CrtModff"},ResidentCrtRoutine{"__RTDynamicCast","CrtDynamicCast"}
};
constexpr std::string_view resident_crt_service(std::string_view routine) noexcept {
    for(const auto& item:resident_crt_routines)if(item.routine==routine)return item.service;
    return {};
}
constexpr std::string_view resident_crt_routine(std::string_view service) noexcept {
    for(const auto& item:resident_crt_routines)if(item.service==service)return item.routine;
    return {};
}
constexpr bool kernel_bitmap_routine(std::string_view symbol){
    return symbol=="RtlSetBit" || symbol=="RtlClearBit" || symbol=="RtlTestBit" || symbol=="RtlFindFirstRunClear";
}
constexpr std::uint64_t guest_thread_page_offset=0x82000;
constexpr std::uint64_t guest_tls_bitmap_page_offset=X64ARM_TLS_BITMAP_PAGE_OFFSET;
constexpr std::uint64_t guest_descriptor_page_offset=0x85000;
static_assert(X64ARM_GUI_TIMING_PAGE_OFFSET>=guest_tls_bitmap_page_offset+GuestMemory::guest_page_size);
static_assert(guest_descriptor_page_offset>=X64ARM_GUI_TIMING_PAGE_OFFSET+GuestMemory::guest_page_size);
constexpr std::uint64_t guest_thread_offset(std::size_t entry) noexcept {
    if(entry<GuestMemory::guest_page_size)return entry;
    return guest_descriptor_page_offset-guest_thread_page_offset+entry-GuestMemory::guest_page_size;
}
// 第一頁與其後各頁的位址不相鄰：任何常式都不可跨過這個頁界，否則後半段會執行到 TLS 位元圖頁。
constexpr bool guest_thread_routines_paged(const auto& routines) noexcept {
    for(const auto& routine:routines)if(routine.entry<GuestMemory::guest_page_size && routine.end>GuestMemory::guest_page_size)return false;
    return true;
}
static_assert(guest_thread_routines_paged(detail::guest_thread_routines) && guest_thread_routines_paged(detail::guest_thread_x86_routines),
              "客體執行緒常式跨過第一頁的頁界：請移動 guest_thread_*.s 的分頁點");
constexpr std::uint64_t guest_io_page_offset=0x8b000;
// CFG 客體快速路徑：常式頁與 4096 項已驗證目標表（直接映射，整個目標位址比對）。
// 檢查入口在 +0x00（rcx 為目標，命中 ret），dispatch 入口在 +0x40（rax 為目標，命中 jmp rax）；
// 兩者只使用 r10／r11 與旗標。未命中經 +0x80／+0x88 的 cell 跳到宿主完整檢查的服務 stub。
// 原始碼：mov %rcx,%r10; shr $4,%r10; mov %rcx,%r11; shr $20,%r11; xor %r11,%r10; and $0xfff,%r10d;
// movabs $table,%r11; cmp %rcx,(%r11,%r10,8); jne slow; ret; slow: jmp *cell(%rip)。
// 0x82000 已由客體執行緒常式使用、0x8b000／0x8c000 為 I/O 完成與配置區狀態頁；快速路徑放在其後，避免啟用時映射重疊。
constexpr std::uint64_t guard_code_page_offset=0x8d000,guard_table_page_offset=0x8e000;
constexpr std::size_t guard_table_entries=4096,guard_table_bytes=guard_table_entries*8;
static_assert(guard_code_page_offset!=guest_thread_page_offset && guard_code_page_offset!=guest_scalar_math_page_offset &&
              guard_code_page_offset!=guest_memory_page_offset && guard_code_page_offset!=guest_io_page_offset);
static_assert(guest_io_page_offset+0x1000<=guard_table_page_offset || guest_io_page_offset>=guard_table_page_offset+guard_table_bytes);
static_assert(guest_thread_page_offset+GuestMemory::guest_page_size<=guest_tls_bitmap_page_offset &&
              guest_tls_bitmap_page_offset+GuestMemory::guest_page_size<=guest_io_page_offset);
constexpr std::size_t guard_check_table_slot=0x1a,guard_dispatch_table_slot=0x5a,guard_slow_check_cell=0x80,guard_slow_dispatch_cell=0x88;
constexpr std::array<std::uint8_t,0x90> guard_fast_code{
    0x49,0x89,0xca,0x49,0xc1,0xea,0x04,0x49,0x89,0xcb,0x49,0xc1,0xeb,0x14,0x4d,0x31,
    0xda,0x41,0x81,0xe2,0xff,0x0f,0x00,0x00,0x49,0xbb,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x4b,0x39,0x0c,0xd3,0x75,0x01,0xc3,0xff,0x25,0x51,0x00,0x00,0x00,0xcc,
    0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,
    0x49,0x89,0xc2,0x49,0xc1,0xea,0x04,0x49,0x89,0xc3,0x49,0xc1,0xeb,0x14,0x4d,0x31,
    0xda,0x41,0x81,0xe2,0xff,0x0f,0x00,0x00,0x49,0xbb,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x4b,0x39,0x04,0xd3,0x75,0x02,0xff,0xe0,0xff,0x25,0x18,0x00,0x00,0x00,
    0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};
// 兩路組關聯：雜湊選出相鄰兩槽（同一快取列），任一槽相符即通過；未命中時宿主以 MRU 置換。
// 交替呼叫兩個同槽目標（例如 vtable 分派）不再互相擠出。來源：同目錄外的組語經 clang 組譯後抄錄，
// RIP 相對跳躍位移指向 0x80／0x88 慢路徑 cell。
constexpr std::array<std::uint8_t,0x90> guard_fast_code_two_way{
    0x49,0x89,0xca,0x49,0xc1,0xea,0x04,0x49,0x89,0xcb,0x49,0xc1,0xeb,0x14,0x4d,0x31,
    0xda,0x41,0x81,0xe2,0xfe,0x0f,0x00,0x00,0x49,0xbb,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x4f,0x8d,0x1c,0xd3,0x49,0x39,0x0b,0x74,0x06,0x49,0x39,0x4b,0x08,0x75,
    0x01,0xc3,0xff,0x25,0x48,0x00,0x00,0x00,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,
    0x49,0x89,0xc2,0x49,0xc1,0xea,0x04,0x49,0x89,0xc3,0x49,0xc1,0xeb,0x14,0x4d,0x31,
    0xda,0x41,0x81,0xe2,0xfe,0x0f,0x00,0x00,0x49,0xbb,0x00,0x00,0x00,0x00,0x00,0x00,
    0x00,0x00,0x4f,0x8d,0x1c,0xd3,0x49,0x39,0x03,0x74,0x06,0x49,0x39,0x43,0x08,0x75,
    0x02,0xff,0xe0,0xff,0x25,0x0f,0x00,0x00,0x00,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,0xcc,
    0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};
// x86 的 GuardCFCheckFunctionPointer 以 ECX 傳目標；未命中回到同一完整檢查。
// 組語來源：tests/tools/cfg_guard_x86.S。保留 EAX、EDX、ECX、EFLAGS 與返回堆疊；
// 每槽同時核對高 32 位為零，空表的 UINT64_MAX 不會誤認成合法 x86 目標。
constexpr std::array<std::uint8_t,0x49> guard_fast_code_x86{
    0x9c,0x50,0x52,0x89,0xc8,0xc1,0xe8,0x04,0x89,0xca,0xc1,0xea,0x14,0x31,0xd0,0x25,
    0xfe,0x0f,0x00,0x00,0x39,0x0c,0xc5,0x44,0x33,0x22,0x11,0x75,0x0c,0x83,0x3c,0xc5,
    0x48,0x33,0x22,0x11,0x00,0x75,0x02,0xeb,0x13,0x39,0x0c,0xc5,0x4c,0x33,0x22,0x11,
    0x75,0x0e,0x83,0x3c,0xc5,0x50,0x33,0x22,0x11,0x00,0x75,0x04,0x5a,0x58,0x9d,0xc3,
    0x5a,0x58,0x9d,0xff,0x25,0x88,0x77,0x66,0x55};
bool guard_two_way() noexcept {
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_CFG_GUARD_WAYS");return !setting || std::string_view(setting)!="1";}();
    return enabled;
}
constexpr std::size_t guard_table_index(std::uint64_t target) noexcept { return static_cast<std::size_t>(((target>>4)^(target>>20))&(guard_table_entries-1)); }
// 只有撤銷可執行映射（含模組卸載）、涉及可執行區段的權限變更、快照還原與模式切換會使已驗證目標失效；
// 新增映射與可執行頁寫入不會，不因此清表。各計數只增不減，差值亦單調。
// 診斷：X64ARM_TRACE_CFG_GUARD 啟用時統計快速路徑未命中（含槽位被其他目標佔用的衝突）與整表清空次數。
struct GuardStatistics {std::uint64_t misses{},collisions{},flushes{};} guard_statistics;
// 入口累積時間診斷（X64ARM_ENTRY_RUNTIME_DIR）同時輸出此統計，供與服務入口次數對照。
bool trace_cfg_guard() noexcept {static const bool enabled=std::getenv("X64ARM_TRACE_CFG_GUARD")!=nullptr || std::getenv("X64ARM_ENTRY_RUNTIME_DIR")!=nullptr;return enabled;}
void report_guard_statistics() noexcept {if(trace_cfg_guard())std::fprintf(stderr,"cfg_guard misses=%llu collisions=%llu flushes=%llu\n",static_cast<unsigned long long>(guard_statistics.misses),static_cast<unsigned long long>(guard_statistics.collisions),static_cast<unsigned long long>(guard_statistics.flushes));}
std::uint64_t guard_table_key(const GuestMemory& memory) noexcept {
    const auto& g=memory.generation_stats();
    return g.executable_unmaps+(g.protect-g.non_executable_protect)+g.restores+g.mode_changes;
}
bool guest_memory_enabled() {
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_GUEST_CRT_MEMORY");return !setting || std::string_view(setting)!="0";}();
    return enabled;
}
bool guest_scalar_math_enabled() {
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_GUEST_SCALAR_MATH");return !setting || std::string_view(setting)!="0";}();
    return enabled && scalar_math_requested();
}
bool guest_strtod_enabled() {
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_GUEST_STRTOD");
        return !setting || std::string_view(setting)!="0";}();
    return enabled;
}
}

void WindowsServices::initialize(GuestMemory& memory, std::u16string_view command_line, const std::filesystem::path& filesystem_root, const std::filesystem::path& c_drive, bool writable_files, const std::filesystem::path& install_root, const std::map<char,std::filesystem::path>& drives, std::string_view certificate_roots_file, bool resident_translation) {
    startup_profile::Scope phase("services","initialize",true);
    if (initialized_) throw std::logic_error("Windows 服務已初始化");
    if (command_line.size() > 32766 || command_line.find(u'\0') != std::u16string_view::npos) throw std::invalid_argument("Windows command line 過長或包含 NUL");
    (void)utf16_to_utf8(command_line);
    if (writable_files && filesystem_root.empty() && c_drive.empty() && install_root.empty() && drives.empty()) throw std::invalid_argument("read-write 模式需要 --fs-root、--c-drive 或 --install-root 映射");
    x86_ = memory.execution_mode() == ExecutionMode::X86;
    const auto& processor=native_processor_information();
    memory.set_processor_identity({processor.name,processor.nominal_mhz,processor.maximum_mhz,0});
    const auto layout=windows_address_layout::for_mode(memory.execution_mode());
    // 保留完整的 provider／gateway 位址空間，包含尚未載入模組的空洞。
    // 只建立虛擬保留，實際 backing 仍隨模組載入；heap、stack、VirtualAlloc 共用此保留表。
    const std::array regions{std::pair{layout.images,windows_address_layout::reserved_capacity},
        std::pair{layout.overflow,windows_address_layout::overflow_capacity}};
    for(const auto& [base,capacity]:regions)
        if(!memory.range_available(GuestAddress{base},capacity))
            throw std::invalid_argument("程式映像占用 Windows provider 保留位址");
    for(const auto& [base,capacity]:regions){
        runtime_.virtual_regions.emplace(base,VirtualRegion{capacity,1U});
        memory.reserve_virtual_range(GuestAddress{base},capacity);
    }
    unresolved_base_=GuestAddress{layout.unresolved};stub_base_=GuestAddress{layout.services};
    callback_return_=GuestAddress{layout.callbacks};startup_entry_=GuestAddress{layout.callbacks+0x10};exception_entry_=GuestAddress{layout.callbacks+0x20};
    thread_return_=GuestAddress{layout.callbacks+0x30};thread_start_=GuestAddress{layout.callbacks+0x40};process_exit_retry_=GuestAddress{layout.callbacks+0x50};
    if (x86_) {
        const auto process_layout=windows_address_layout::process_for_mode(ExecutionMode::X86);
        command_line_address_ = GuestAddress{process_layout.command_line}; runtime_base_ = GuestAddress{process_layout.runtime};
        teb_base_ = GuestAddress{process_layout.teb}; peb_base_ = GuestAddress{process_layout.peb}; exception_base_ = GuestAddress{process_layout.exceptions};
        next_allocation_ = 0x10000000; runtime_.next_virtual = 0x30000000; runtime_.next_module_base = 0x50000000;
    }
    // 配置政策實驗：從低位址空洞搜尋，讓完整頁可使用既有直接頁表。
    // 不縮減 x64 位址上限；共用 allocator 仍避開映射、保留區及存活物件，必要時向高位址延伸。
    if(!x86_){
        const auto* setting=std::getenv("X64ARM_LOW_HEAP");
        if(setting && std::string_view(setting)=="1")next_allocation_=0x10000000;
        const auto* virtual_setting=std::getenv("X64ARM_LOW_VIRTUAL");
        if(virtual_setting && std::string_view(virtual_setting)=="1")runtime_.next_virtual=0x30000000;
    }
    // 客體可讀取函式入口（例如檢查 inline hook）。每個 16-byte host gateway
    // 提供可讀、不可寫的 trap 編碼；執行仍由精確入口的 services dispatch 完成。
    // 未登錄／偏移入口不會因映射存在而回傳成功，UD2 仍走非法指令契約。
    const auto gateway=[&](GuestAddress base,std::size_t requested){
        if(requested>windows_address_layout::gateway_capacity)throw std::runtime_error("Windows gateway 超出固定配置容量");
        const auto size=(requested+GuestMemory::guest_page_size-1)&~(GuestMemory::guest_page_size-1);
        std::vector<std::uint8_t> bytes(size);
        for(std::size_t n=0;n<size;n+=2){bytes[n]=0x0f;bytes[n+1]=0x0b;}
        // SYSENTER 返回固定入口的真正 RET；與 gateway 一次建立可執行映射，
        // 不用唯讀資料更新接口修改程式碼，返回位址仍由 CPU 做權限／故障檢查。
        if(x86_ && base==callback_return_ && size>=0x100){
            bytes[0xf0]=0xc3;
            // 由可複製的 NT 入口 CALL 進來，EDX 指向返回框架；參數在 EDX+8。
            // CPU SYSENTER 沿用共用 NT 派送、等待、回呼與暫借堆疊恢復契約。
            const std::array<std::uint8_t,5> transition{0x8b,0xd4,0x0f,0x34,0xc3};
            std::copy(transition.begin(),transition.end(),bytes.begin()+0xf8);
        }
        memory.map(base,size,read_execute,bytes);
    };
    {startup_profile::Scope gateways("services","gateways",true);
        gateway(stub_base_,(services.size()+runtime_service_descriptors().size())*16);
        gateway(unresolved_base_,4096*16); // 與 bind_import 的已登錄數量上限一致。
        gateway(callback_return_,4096); // 內部回呼與 stock WNDPROC 同一入口頁。
        initialize_gui_timing(memory);
        static const bool guest_io=[] {const auto* setting=std::getenv("X64ARM_GUEST_IO_COMPLETION");
            return !setting || std::string_view(setting)!="0";}();
        if(detail::io_wait_fastpath_enabled() && guest_io && trace_services_.empty() && !startup_profile::enabled()){
            static_assert(detail::guest_io_completion_code.size()<=GuestMemory::guest_page_size);
            static_assert(guest_io_page_offset+0x1000<=guard_table_page_offset || guest_io_page_offset>=guard_table_page_offset+guard_table_bytes);
            guest_io_completion_=GuestAddress{callback_return_.value+guest_io_page_offset};
            std::vector<std::uint8_t> bytes(GuestMemory::guest_page_size,0xcc);
            std::copy(detail::guest_io_completion_code.begin(),detail::guest_io_completion_code.end(),bytes.begin());
            memory.map(guest_io_completion_,GuestMemory::guest_page_size,read_execute,bytes);
        }
        static const bool thread_routines=[] {const auto* setting=std::getenv("X64ARM_GUEST_THREAD");
            return !setting || std::string_view(setting)!="0";}();
        if(thread_routines && trace_services_.empty() && !startup_profile::enabled()){
            constexpr auto capacity=GuestMemory::guest_page_size+guest_io_page_offset-guest_descriptor_page_offset;
            static_assert(detail::guest_thread_code.size()<=capacity && detail::guest_thread_x86_code.size()<=capacity);
            static_assert(std::tuple_size_v<decltype(runtime_.tls_used)> == detail::guest_thread_tls_slots);
            static_assert(detail::guest_thread_x86_tls_slots == detail::guest_thread_tls_slots);
            // 唯讀程式碼與可變 TEB 分離；每次讀取當前 FS／GS，不保存上一執行緒的值。
            guest_thread_routines_=GuestAddress{callback_return_.value+guest_thread_page_offset};
            // FlsGetValue 客體常式讀 TEB 鏡像。微基準每次約省 33 ns，但 703／103 同成品對照開啟反而慢 1–3%
            // （跨客體碼頁呼叫的成本高於常駐執行緒邊界），預設關閉；X64ARM_GUEST_FLS=1 才維護鏡像並導向常式。
            static const bool fls_routines=[] {const auto* setting=std::getenv("X64ARM_GUEST_FLS");return setting && std::string_view(setting)=="1";}();
            fls_mirror_=!x86_ && fls_routines;
            // 初始化時為各客體常式填入原服務入口，之後程式頁保持唯讀可執行。
            const auto table=runtime_service_descriptors();
            const auto code=x86_?std::span<const std::uint8_t>{detail::guest_thread_x86_code}:
                                  std::span<const std::uint8_t>{detail::guest_thread_code};
            const auto size=(code.size()+GuestMemory::guest_page_size-1) & ~(GuestMemory::guest_page_size-1);
            std::vector<std::uint8_t> bytes(size,0xcc);
            std::copy(code.begin(),code.end(),bytes.begin());
            // 配置生命週期由協調者管理，讀寫槽本身留在客體。獨立共享頁不佔用 TEB／FLS 鏡像，
            // 新執行緒不需複製配置狀態；其新映射 TEB 的 TLS 值仍由零開始。
            guest_tls_bitmap_=GuestAddress{callback_return_.value+guest_tls_bitmap_page_offset};
            std::vector<std::uint8_t> bitmap(GuestMemory::guest_page_size);
            for(std::size_t index=0;index<runtime_.tls_used.size();++index)
                if(runtime_.tls_used[index])bitmap[index/8]|=static_cast<std::uint8_t>(1U<<(index%8));
            memory.map(guest_tls_bitmap_,GuestMemory::guest_page_size,read_write,bitmap);
            const auto bitmap_patch=x86_?detail::guest_thread_x86_tls_bitmap_patch:detail::guest_thread_tls_bitmap_patch;
            const unsigned bitmap_width=x86_?4U:8U;
            if(bitmap_patch+bitmap_width>code.size() || (x86_ && guest_tls_bitmap_.value>UINT32_MAX))
                throw std::logic_error("TLS 配置位元圖位址修補超出常式或 Win32 範圍");
            for(unsigned n=0;n<bitmap_width;++n)bytes[bitmap_patch+n]=static_cast<std::uint8_t>(guest_tls_bitmap_.value>>(8*n));
            if(!x86_)for(const auto patch:detail::guest_thread_once_cache_patches){
                if(patch+8>code.size())throw std::logic_error("INIT_ONCE 鏡像位址修補超出常式");
                for(unsigned n=0;n<8;++n)bytes[patch+n]=static_cast<std::uint8_t>(guest_tls_bitmap_.value>>(8*n));
            }
            const auto language_patch=x86_?detail::guest_thread_x86_language_groups_patch:detail::guest_thread_language_groups_patch;
            if(language_patch+4>code.size())throw std::logic_error("NLS 語言群組位元圖超出客體常式");
            const auto language_groups=windows_nls_language_group_mask();
            for(unsigned n=0;n<4;++n)bytes[language_patch+n]=static_cast<std::uint8_t>(language_groups>>(8*n));
            const auto timing_patches=x86_?std::span<const std::size_t>{detail::guest_thread_x86_gui_timing_patches}:
                                           std::span<const std::size_t>{detail::guest_thread_gui_timing_patches};
            for(const auto patch:timing_patches){
                if(patch+bitmap_width>code.size())throw std::logic_error("GUI 時序常式位址修補超界");
                for(unsigned n=0;n<bitmap_width;++n)bytes[patch+n]=static_cast<std::uint8_t>(gui_timing_cell_.value>>(8*n));
            }
            const auto patch_services=[&](const auto& routines,unsigned width){for(const auto& routine:routines){
                if(const auto offset=detail::crt_startup_cell_offset(routine.symbol)){
                    // mov eax/rax, imm；ret。將程序的共用資料格位址綁入唯讀程式頁。
                    const auto opcode_size=x86_?1U:2U;
                    if(routine.end-routine.entry!=opcode_size+width+1 || bytes[routine.entry+opcode_size-1]!=0xb8 ||
                       bytes[routine.end-1]!=0xc3 || (!x86_ && bytes[routine.entry]!=0x48))
                        throw std::logic_error("CRT 啟動資料常式的位址欄位不符");
                    const auto cell=runtime_base_.value+*offset;
                    for(unsigned n=0;n<width;++n)bytes[routine.entry+opcode_size+n]=static_cast<std::uint8_t>(cell>>(8*n));
                }
                if(!routine.slot)continue;
                const auto d3d12_list=routine.symbol.starts_with("D3D12List");
                const auto d3d12_device=routine.symbol.starts_with("D3D12Device");
                const auto d3d12_resource=routine.symbol.starts_with("D3D12Resource");
                const auto d3d11=routine.symbol.starts_with("D3D11");
                const auto crt_routine=resident_crt_service(routine.symbol);
                const bool crt_slow=!crt_routine.empty() || routine.symbol=="_get_errno" || routine.symbol=="_get_doserrno" || routine.symbol.starts_with("_difftime");
                const auto security_family=security_thread_family(routine.symbol);
                const auto family=!security_family.empty()?security_family:kernel_identity::current(routine.symbol)?"ntoskrnl.exe":routine.symbol.ends_with("InterlockedCompareExchange64")?"internal-interlocked64":crt_slow?"crt":(d3d12_list || d3d12_device || d3d12_resource)?"internal-d3d12":routine.symbol.starts_with("Gdi")?"gdi32.dll":routine.symbol.starts_with("RtlRun")?"ntdll.dll":routine.symbol.starts_with("vk")?"vulkan-1.dll":"kernel32.dll";
                const auto found=std::find_if(table.begin(),table.end(),[&](const auto& d){
                    if(d3d11)return d.family=="internal-d3d11" && d.symbol==routine.symbol.substr(5);
                    if(d.family!=family)return false;
                    if(d3d12_list)return d.symbol.starts_with("List.") && d.symbol.substr(5)==routine.symbol.substr(9);
                    if(d3d12_device)return d.symbol.starts_with("Device.") && d.symbol.substr(7)==routine.symbol.substr(11);
                    if(d3d12_resource)return d.symbol.starts_with("Resource.") && d.symbol.substr(9)==routine.symbol.substr(13);
                    return d.symbol==(crt_routine.empty()?routine.symbol:crt_routine);
                });
                if(found==table.end() || routine.slot+width>code.size())throw std::logic_error("客體執行緒常式的原服務或慢路徑不存在");
                const auto stub=stub_base_.value+(services.size()+static_cast<std::size_t>(found-table.begin()))*16;
                if(width==4 && stub>UINT32_MAX)throw std::logic_error("客體執行緒常式的原服務超出 Win32 範圍");
                for(unsigned n=0;n<width;++n)bytes[routine.slot+n]=static_cast<std::uint8_t>(stub>>(8*n));
            }};
            if(x86_)patch_services(detail::guest_thread_x86_routines,4);
            else patch_services(detail::guest_thread_routines,8);
            const std::span<const std::uint8_t> pages(bytes);
            memory.map(guest_thread_routines_,GuestMemory::guest_page_size,read_execute,pages.first(GuestMemory::guest_page_size));
            // 第二頁與第一頁中間保留 TLS 與 GUI 資料；兩種架構以同一個偏移換算入口。
            if(code.size()>GuestMemory::guest_page_size)
                memory.map(GuestAddress{callback_return_.value+guest_descriptor_page_offset},pages.size()-GuestMemory::guest_page_size,
                           read_execute,pages.subspan(GuestMemory::guest_page_size));
        }
        if(!x86_ && guest_memory_enabled()){
            // 小型記憶體常式以客體碼提供；長度較大時尾跳的目的地即原服務 stub。
            const auto table=runtime_service_descriptors();
            std::vector<std::uint8_t> bytes(GuestMemory::guest_page_size,0xcc);
            std::copy(guest_crt_code.begin(),guest_crt_code.end(),bytes.begin());
            // memcpy／memmove／RtlMoveMemory／memset 留在客體處理的長度上限（常式內 cmp r8,imm32 的立即值）。無競爭微基準的損益平衡約 memcpy 3 KB、memset 8 KB，
            // 但遊戲內服務要搶映射鎖（33 號遠征隊平均約 800 ns，無競爭約 100 ns）。8 KB 時最差只比服務多約 120 ns，32 KB 明顯變差。X64ARM_GUEST_CRT_LIMIT=<位元組>。
            static const std::uint32_t crt_limit=[] {const auto* text=std::getenv("X64ARM_GUEST_CRT_LIMIT");return text?static_cast<std::uint32_t>(std::strtoul(text,nullptr,0)):UINT32_C(0x2000);}();
            for(const unsigned routine:{0x000U,0x080U,0x100U,0x180U,0x200U})std::memcpy(bytes.data()+routine+6,&crt_limit,sizeof(crt_limit));
            for(const auto& routine:guest_memory_routines){
                const auto found=std::find_if(table.begin(),table.end(),[&](const auto& d){return d.family==routine.family && d.symbol==routine.symbol;});
                if(found==table.end())throw std::logic_error("客體 CRT 常式缺少對應服務");
                const auto stub=stub_base_.value+(services.size()+static_cast<std::size_t>(found-table.begin()))*16;
                for(unsigned n=0;n<8;++n)bytes[routine.slot+n]=static_cast<std::uint8_t>(stub>>(8*n));
            }
            guest_memory_routines_=GuestAddress{callback_return_.value+guest_memory_page_offset};
            memory.map(guest_memory_routines_,GuestMemory::guest_page_size,read_execute,bytes);
            // D3D11 命令串流的環狀緩衝與共用區：合成呼叫框架與參數副本要能以客體位址讀取。放在保留範圍之後、直接 MMU 視窗頂端前的 13 MiB 空隙，不影響客體位址配置。
            d3d11_stream_setup(memory,callback_return_.value+windows_address_layout::gateway_capacity);
        }
        // PE32 沒有客體常式頁；process heap 的小型配置仍可由服務端使用同一套 chunk 級距配置區。
        if(x86_)(void)guest_heap_setup(memory);
        // PE32 的 D3D11 命令串流：環與共用區接在固定 gateway 之後（0x7f300000 起 12 MiB，KUSER_SHARED_DATA 之前），
        // 合成框架與參數副本都在 32 位元位址內；位址已被占用就不建立（維持 worker 同步執行）。
        if(x86_)d3d11_stream_setup(memory,callback_return_.value+windows_address_layout::gateway_capacity);
        if(!x86_ && guest_scalar_math_enabled()){
            // 沿用客體 CRT 常式與 resolver；一般數值不經 HostServices 或物化完整 GuestState。
            // 只在初始化填入各自原服務的慢路徑，之後程式頁保持唯讀且可執行。
            static_assert(detail::guest_scalar_math_code.size()<=GuestMemory::guest_page_size);
            const auto table=runtime_service_descriptors();
            std::vector<std::uint8_t> bytes(GuestMemory::guest_page_size,0xcc);
            std::copy(detail::guest_scalar_math_code.begin(),detail::guest_scalar_math_code.end(),bytes.begin());
            // 小物件配置區：狀態頁位址寫入配置常式慢路徑 slot 前 8 bytes 的 cell；未啟用時保持 0，常式一律交回原服務。
            const bool heap=guest_heap_setup(memory);
            const bool locale_lock=guest_locale_lock_setup(memory);
            for(const auto& routine:detail::guest_scalar_math_routines){
                // Heap* 常式的慢路徑是 kernel32 核心服務（stub 依核心表索引），其餘為 CRT 擴充 descriptor。
                std::uint64_t stub=0;
                if(routine.symbol.starts_with("Heap")){
                    const auto core=std::find_if(services.begin(),services.end(),[&](const auto& service){return service.name==routine.symbol;});
                    if(core==services.end() || routine.slot+8>detail::guest_scalar_math_code.size())throw std::logic_error("客體純量常式的原服務或慢路徑不存在");
                    stub=stub_base_.value+static_cast<std::size_t>(core-services.begin())*16;
                }else{
                    const auto found=std::find_if(table.begin(),table.end(),[&](const auto& d){return d.family=="crt" && d.symbol==routine.symbol;});
                    if(found==table.end() || routine.slot+8>detail::guest_scalar_math_code.size())throw std::logic_error("客體純量常式的原服務或慢路徑不存在");
                    stub=stub_base_.value+(services.size()+static_cast<std::size_t>(found-table.begin()))*16;
                }
                for(unsigned n=0;n<8;++n)bytes[routine.slot+n]=static_cast<std::uint8_t>(stub>>(8*n));
                const bool heap_routine=routine.symbol=="malloc" || routine.symbol=="free" || routine.symbol=="_aligned_malloc" || routine.symbol=="_aligned_free" ||
                    routine.symbol=="HeapAlloc" || routine.symbol=="HeapFree";
                if(heap && heap_routine)for(unsigned n=0;n<8;++n)bytes[routine.slot-8+n]=static_cast<std::uint8_t>(guest_heap_state_.value>>(8*n));
                const bool locale_routine=routine.symbol=="_lock_locales" || routine.symbol=="_unlock_locales";
                if(locale_lock && locale_routine)for(unsigned n=0;n<8;++n)bytes[routine.slot-8+n]=static_cast<std::uint8_t>(guest_locale_lock_state_.value>>(8*n));
            }
            guest_scalar_math_routines_=GuestAddress{callback_return_.value+guest_scalar_math_page_offset};
            memory.map(guest_scalar_math_routines_,GuestMemory::guest_page_size,read_execute,bytes);
        }
        initialize_guest_crt_algorithms(memory,GuestAddress{stub_base_.value+services.size()*16});
        initialize_guest_msvcp90(memory);
        initialize_guest_com_agile(memory);
        static const bool mf_image_lowering=[] {const auto* v=std::getenv("X64ARM_GUEST_MF_IMAGE");return !v || std::string_view(v)!="0";}();
        if(mf_image_lowering && trace_services_.empty() && !startup_profile::enabled())
            mf_image::initialize(memory,runtime_.builtin_images,x86_,callback_return_.value);
        static const bool hid_arrays_lowering=[] {
            const auto* value=std::getenv("X64ARM_GUEST_HID_ARRAYS");
            return !value || std::string_view(value)!="0";
        }();
        static const bool usb_descriptors_lowering=[] {
            const auto* value=std::getenv("X64ARM_GUEST_USB_DESCRIPTORS");
            return !value || std::string_view(value)!="0";
        }();
        static const bool icu_character_lowering=[] {
            const auto* value=std::getenv("X64ARM_GUEST_ICU_CHARACTER");
            return !value || std::string_view(value)!="0";
        }();
        struct PrivateImageImport {std::string_view module,symbol;bool host_only=false;std::string_view service_family{};};
        const auto initialize_guest_image=[&](std::uint64_t base,std::span<const std::uint8_t> bytes,
                std::u16string_view path,std::span<const std::string_view> heap_imports={},
                std::span<const PrivateImageImport> other_imports={},std::size_t slots=1,std::string_view writable_export={}){
            auto parsed=parse_pe_image(bytes,GuestAddress{base},true,memory.limit());
            const auto allowed=[&](std::string_view module,std::string_view symbol){
                return std::ranges::count_if(parsed.imports,[&](const auto& item){
                    return item.dll==module && !item.by_ordinal && item.symbol==symbol;
                })==1;
            };
            if(parsed.metadata.image_size>windows_address_layout::module_stride*slots || !parsed.delay_imports.empty() ||
               parsed.imports.size()!=heap_imports.size()+other_imports.size() ||
               !std::ranges::all_of(heap_imports,[&](auto name){return allowed("KERNEL32.dll",name);}) ||
               !std::ranges::all_of(other_imports,[&](const auto& item){return allowed(item.module,item.symbol);}))
                throw std::logic_error("常駐映像的大小或匯入不符："+utf16_to_utf8(path));
            auto image=parsed.runtime;
            image.private_code=true;
            image.path=path;
            for(auto& [name,entry]:image.export_names)entry=image.export_ordinals.at(entry);
            image.export_ordinals.clear();
            const auto writable_rva=writable_export.empty()?0U:image.export_names.at(std::string(writable_export));
            bool writable_mapped=false;
            for(auto& mapping:parsed.mappings){
                if(writable_rva && writable_rva>=mapping.rva && writable_rva-mapping.rva<mapping.bytes.size()){
                    if(mapping.permissions!=read_write)throw std::logic_error("私有資料匯出必須位於可讀寫且不可執行的區段");
                    writable_mapped=true;
                }else mapping.permissions=(mapping.permissions&permission(Access::Execute))?read_execute:permission(Access::Read);
            }
            if(writable_rva && !writable_mapped)throw std::logic_error("私有資料匯出缺少映射");
            if(guest_scalar_math_routines_.value && base==crt_output_format::image_address(false)){
                // 在映射為 RX 之前安裝既有的小物件配置常式。常式只含相對分支與本地 slot，
                // 使用同一個配置區與執行緒快取，只有失敗時呼叫的宿主服務依 CRT 版本區分。
                for(const auto& owner:crt_output_format::providers){
                    if(!owner.index)continue;
                    for(const auto& entry:detail::guest_scalar_math_routines){
                        if(entry.symbol!="malloc" && entry.symbol!="_aligned_malloc")continue;
                        const auto rva=image.export_names.at(std::string(owner.prefix)+std::string(entry.symbol));
                        const auto count=entry.slot+8-entry.entry;
                        auto mapping=std::ranges::find_if(parsed.mappings,[&](const auto& m){
                            return m.permissions==read_execute && rva>=m.rva && rva-m.rva+count<=m.bytes.size();
                        });
                        if(mapping==parsed.mappings.end() || count>384)throw std::logic_error("版本化 CRT 配置常式與映像區段不符");
                        auto dest=std::span(mapping->bytes).subspan(rva-mapping->rva,count);
                        memory.read(GuestAddress{guest_scalar_math_routines_.value+entry.entry},dest);
                        const auto stub=host_service_stub(owner.module,entry.symbol).value;
                        if(!stub)throw std::logic_error("版本化 CRT 配置常式缺少宿主回退");
                        std::memcpy(dest.data()+count-8,&stub,8);
                    }
                }
            }
            map_pe_image(memory,parsed);
            if(!parsed.imports.empty())
                bind_pe_imports(memory,parsed,[&](const PeImport& item){
                    const auto spec=std::ranges::find_if(other_imports,[&](const auto& entry){
                        return entry.module==item.dll && entry.symbol==item.symbol;
                    });
                    // 內建客體映像的 GetLastError／SetLastError 直接綁到客體執行緒常式（只讀寫 TEB）。這裡在主映像載入前執行，
                    // guest_thread_routine() 還不會回傳位址，原本因此綁到服務入口：std::_Lockit 的客體常式每次建構／解構各呼叫一次，
                    // 用到 iostream／locale 的程式每幀上萬次（Tales of Symphonia 約 7000＋7000）都離開轉譯碼。
                    // X64ARM_GUEST_IMAGE_THREAD_ROUTINES=0 關閉。2026-12-01 Tales of Symphonia 教室場景 4 vCPU：關 22.3、開 29.0～29.2 FPS（遊戲鎖 30），
                    // 程序 CPU 約 145% 不變（開場動畫段吃 CPU 是 LOOP 指令與遊戲自己的 Sleep(0) 忙等，與此無關）。
                    static const bool image_thread_routines=[] {const auto* value=std::getenv("X64ARM_GUEST_IMAGE_THREAD_ROUTINES");return !value || std::string_view(value)!="0";}();
                    if(image_thread_routines && guest_thread_routines_.value && (item.symbol=="GetLastError" || item.symbol=="SetLastError") &&
                       (item.dll=="KERNEL32.dll" || item.dll=="kernel32.dll")){
                        if(x86_){for(const auto& routine:detail::guest_thread_x86_routines)if(routine.symbol==item.symbol)return GuestAddress{guest_thread_routines_.value+guest_thread_offset(routine.entry)};}
                        else for(const auto& routine:detail::guest_thread_routines)if(routine.symbol==item.symbol)return GuestAddress{guest_thread_routines_.value+guest_thread_offset(routine.entry)};
                    }
                    if(spec==other_imports.end())return resolve_service(item.dll,item.symbol,true);
                    return resolve_service(spec->service_family.empty()?std::string_view(item.dll):spec->service_family,
                                           item.symbol,true,!spec->host_only);
                });
            runtime_.builtin_images.emplace(base,std::move(image));
        };
        const auto narrow_put=msvcp_num_put_output::sputc(false,x86_);
        const auto wide_put=msvcp_num_put_output::sputc(true,x86_);
        const PrivateImageImport lockit_imports[]{
            {"msvcp60.dll",narrow_put},{"msvcp60.dll",wide_put},{"msvcp90.dll",narrow_put},{"msvcp90.dll",wide_put},
            {"msvcp100.dll",narrow_put},{"msvcp100.dll",wide_put},{"msvcp140.dll",narrow_put},{"msvcp140.dll",wide_put},
            {"msvcp90.dll","_Tolower",true},{"msvcp90.dll","_Toupper",true},
            {"msvcp90.dll","_Towlower",true},{"msvcp90.dll","_Towupper",true},
            {"msvcp90.dll","_Mbrtowc",true},{"msvcp90.dll","_Wcrtomb",true},{"msvcp90.dll","?_Xran@ctype_base@std@@KAXXZ",true},
            {"msvcp140.dll","_Tolower",true},{"msvcp140.dll","_Toupper",true},
            {"msvcp140.dll","_Towlower",true},{"msvcp140.dll","_Towupper",true},
            {"msvcp140.dll","_Mbrtowc",true},{"msvcp140.dll","_Wcrtomb",true},{"ucrtbase.dll","memcpy_s",true},
            {"KERNEL32.dll","EnterCriticalSection"},{"KERNEL32.dll","LeaveCriticalSection"},
            {"KERNEL32.dll","EncodePointer"},{"KERNEL32.dll","DecodePointer"},{"ucrtbase.dll","abort"},
            {"KERNEL32.dll","InitOnceExecuteOnce"},{"KERNEL32.dll","InitializeCriticalSection"},{"KERNEL32.dll","GetStringTypeW"},
            {"KERNEL32.dll","GetLastError"},{"KERNEL32.dll","SetLastError"},
            {"KERNEL32.dll","DeleteCriticalSection"},{"KERNEL32.dll","InitOnceInitialize"},
            {"KERNEL32.dll","AcquireSRWLockExclusive"},{"KERNEL32.dll","ReleaseSRWLockExclusive"},
            {"KERNEL32.dll","AcquireSRWLockShared"},{"KERNEL32.dll","ReleaseSRWLockShared"},
            {"KERNEL32.dll","TlsAlloc"},{"KERNEL32.dll","TlsFree"},{"KERNEL32.dll","TlsGetValue"},{"KERNEL32.dll","TlsSetValue"},
            {"KERNEL32.dll","CompareStringA"},{"KERNEL32.dll","CompareStringW"},{"KERNEL32.dll","CompareStringEx"},
            {"KERNEL32.dll","LCMapStringW"},{"KERNEL32.dll","LCMapStringEx"},{"KERNEL32.dll","GetLocaleInfoW"},
            {"KERNEL32.dll","GetCPInfo"},{"KERNEL32.dll","MultiByteToWideChar"},{"KERNEL32.dll","WideCharToMultiByte"},
            {"KERNEL32.dll","LocalAlloc"},{"KERNEL32.dll","LocalFree"},{"ucrtbase.dll","___lc_codepage_func",true,"crt"},
            {"ucrtbase.dll","_lock_locales"},{"ucrtbase.dll","_unlock_locales"}
        };
        static constexpr PrivateImageImport propsys_imports[]{
            {"PROPSYS.dll","PropVariantToInt16",true},{"PROPSYS.dll","PropVariantToUInt16",true},
            {"PROPSYS.dll","PropVariantToInt32",true},{"PROPSYS.dll","PropVariantToUInt32",true},
            {"PROPSYS.dll","PropVariantToInt64",true},{"PROPSYS.dll","PropVariantToUInt64",true},
            {"PROPSYS.dll","PropVariantToDouble",true},{"PROPSYS.dll","PropVariantToBoolean",true},
            {"PROPSYS.dll","PropVariantToVariant",true},{"PROPSYS.dll","PropVariantGetStringElem",true},
            {"ole32.dll","StgConvertPropertyToVariant",true},{"ole32.dll","StgConvertVariantToProperty",true},
            {"SHLWAPI.dll","StrRetToBSTR"},{"SHLWAPI.dll","StrRetToStrW"},{"OLEAUT32.dll","VariantTimeToDosDateTime"},
            {"PROPSYS.dll","PropVariantCompareEx",true},{"PROPSYS.dll","PropVariantChangeType",true},{"PROPSYS.dll","PropVariantToFileTime",true},
            {"PROPSYS.dll","PropVariantToStringAlloc",true},{"KERNEL32.dll","lstrcmpW"},{"OLEAUT32.dll","SysFreeString"},
            {"ole32.dll","PropVariantClear"},{"KERNEL32.dll","GetStringTypeW"},{"ole32.dll","FreePropVariantArray"},{"ole32.dll","CoTaskMemRealloc"},
            {"OLEAUT32.dll","SafeArrayCreateVector"},{"ole32.dll","PropVariantCopy"},{"ole32.dll","CoTaskMemFree"},
            {"OLEAUT32.dll","SysAllocStringLen"},{"OLEAUT32.dll","VariantCopyInd"},{"OLEAUT32.dll","VariantClear"},
            {"ole32.dll","CoTaskMemAlloc"},{"USER32.dll","LoadStringW"}};
        const auto ip_module=x86_?"NTDLL.dll":"ntdll.dll";
        const PrivateImageImport adsi_imports[]{
            {ip_module,"RtlIpv4StringToAddressExW"},{ip_module,"RtlIpv6StringToAddressExW"},
            {"KERNEL32.dll","LocalAlloc"},{"KERNEL32.dll","LocalFree"}};
        const char* adsi_setting=std::getenv("X64ARM_GUEST_ADSI_ENUMERATOR");
        if ((!adsi_setting || std::string_view(adsi_setting)!="0") && trace_services_.empty() && !startup_profile::enabled())
            initialize_guest_image(adsi_enumerator_base(x86_),x86_?std::span<const std::uint8_t>{adsi_enumerator::image_x86}:
                std::span<const std::uint8_t>{adsi_enumerator::image_x64},u"[guest-adsi-enumerator]",{},adsi_imports);
        initialize_guest_image(propsys_scalar_base(x86_),x86_?std::span<const std::uint8_t>{propsys_scalar::image_x86}:
            std::span<const std::uint8_t>{propsys_scalar::image_x64},u"[guest-propsys-scalar]",{},propsys_imports);
        static constexpr PrivateImageImport bag_imports[]{
#define BAG_IMPORT(module,name) {module,#name},
#include "propsys_bag_imports.inc"
#undef BAG_IMPORT
        };
        initialize_guest_image(propsys_bag_base(x86_),x86_?std::span<const std::uint8_t>{propsys_bag::image_x86}:
            std::span<const std::uint8_t>{propsys_bag::image_x64},u"[guest-propsys-bag]",{},bag_imports,1,"ShellCompatState");
        static constexpr PrivateImageImport store_imports[]{
#define STORE_IMPORT(module,name) {module,#name},
#include "propsys_memstore_imports.inc"
#undef STORE_IMPORT
        };
        initialize_guest_image(propsys_memstore_base(x86_),x86_?std::span<const std::uint8_t>{propsys_memstore::image_x86}:
            std::span<const std::uint8_t>{propsys_memstore::image_x64},u"[guest-propsys-memstore]",{},store_imports);
        static constexpr PrivateImageImport sdp_imports[]{
            {"KERNEL32.dll","GetLocaleInfoW"},{"KERNEL32.dll","GetThreadLocale"},
            {"KERNEL32.dll","MultiByteToWideChar"},{"KERNEL32.dll","SetLastError"}};
        initialize_guest_image(bluetooth_sdp_base(x86_),x86_?std::span<const std::uint8_t>{bluetooth_sdp::image_x86}:
            std::span<const std::uint8_t>{bluetooth_sdp::image_x64},u"[guest-bluetooth-sdp]",{},sdp_imports);
        const auto lockit_base=msvcp_lockit::image_address(x86_);
        initialize_guest_image(lockit_base,x86_?std::span<const std::uint8_t>{msvcp_lockit::image_x86}:
            std::span<const std::uint8_t>{msvcp_lockit::image_x64},u"[guest-msvcp-lockit]",{},lockit_imports,msvcp_lockit::image_slots,"guest_stl_lock_banks");
        auto& lock_exports=runtime_.builtin_images.at(lockit_base).export_names;
        const auto once_slow=std::bit_cast<std::array<std::uint8_t,8>>(host_service_stub("internal-msvcp","LegacyOnce").value);
        memory.initialize_readonly(GuestAddress{lockit_base+lock_exports.at("guest_legacy_once_slow")},
            std::span(once_slow).first(x86_?4U:8U));
        static const auto latin1_masks=[]{
            std::array<std::uint16_t,256> masks{};
            for(unsigned i=0;i<masks.size();++i)masks[i]=windows_nls_character_type(static_cast<char16_t>(i),1);
            return std::bit_cast<std::array<std::uint8_t,512>>(masks);
        }();
        const auto ctype_latin1=lockit_base+lock_exports.at("guest_ctype_classic_masks")+latin1_masks.size();
        memory.initialize_readonly(GuestAddress{ctype_latin1},latin1_masks);
        runtime_.msvcp_global_locks=lockit_base+lock_exports.at("guest_stl_lock_banks");
        const auto sync_routines=lockit_base+lock_exports.at("ios_sync_routines");
        const unsigned sync_stride=x86_?4U:8U;
        constexpr std::string_view ctype_names[]{"_Getwctype","_Getwctypes","_Tolower","_Toupper","_Towlower","_Towupper"};
        const auto ctype_routines=ctype_latin1+latin1_masks.size();
        for(unsigned layout_index=0;layout_index<2;++layout_index)for(unsigned op=0;op<std::size(ctype_names);++op){
            const auto offset=(layout_index*std::size(ctype_names)+op)*sync_stride;
            const auto target=memory.load(GuestAddress{ctype_routines+offset},static_cast<std::uint8_t>(sync_stride*8));
            if(target<=lockit_base || target-lockit_base>=windows_address_layout::module_stride)
                throw std::logic_error("字元分類常式超出映像");
            lock_exports.emplace(std::string(layout_index?"modern":"old")+std::string(ctype_names[op]),static_cast<std::uint32_t>(target-lockit_base));
        }
        for(std::size_t row=0;row<msvcp_standard_outputs::modules.size();++row){
            const auto dll=msvcp_standard_outputs::modules[row];
            if(msvcp_standard_outputs::streams(dll,x86_).empty())continue;
            const auto entry=memory.load(GuestAddress{sync_routines+row*sync_stride},static_cast<std::uint8_t>(sync_stride*8));
            if(entry<=lockit_base || entry-lockit_base>=windows_address_layout::module_stride)
                throw std::logic_error("CRT 串流同步常式超出映像");
            lock_exports.emplace(std::string(dll),static_cast<std::uint32_t>(entry-lockit_base));
        }
        const std::string_view getloc=x86_?"?getloc@ios_base@std@@QBE?AVlocale@2@XZ":"?getloc@ios_base@std@@QEBA?AVlocale@2@XZ";
        const std::string_view peek_byte=x86_?"?sgetc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QAEHXZ":"?sgetc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEAAHXZ";
        const std::string_view take_byte=x86_?"?sbumpc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QAEHXZ":"?sbumpc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEAAHXZ";
        const std::string_view peek_wide=x86_?"?sgetc@?$basic_streambuf@GU?$char_traits@G@std@@@std@@QAEGXZ":"?sgetc@?$basic_streambuf@GU?$char_traits@G@std@@@std@@QEAAGXZ";
        const std::string_view take_wide=x86_?"?sbumpc@?$basic_streambuf@GU?$char_traits@G@std@@@std@@QAEGXZ":"?sbumpc@?$basic_streambuf@GU?$char_traits@G@std@@@std@@QEAAGXZ";
        const std::string_view classify_byte=x86_?"?is@?$ctype@D@std@@QBE_NFD@Z":"?is@?$ctype@D@std@@QEBA_NFD@Z";
        const std::string_view string8=x86_?"??0?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QAE@PBDABV?$allocator@D@1@@Z":
            "??0?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@QEAA@PEBDAEBV?$allocator@D@1@@Z";
        const std::string_view string16=x86_?"??0?$basic_string@GU?$char_traits@G@std@@V?$allocator@G@2@@std@@QAE@PBGABV?$allocator@G@1@@Z":
            "??0?$basic_string@GU?$char_traits@G@std@@V?$allocator@G@2@@std@@QEAA@PEBGAEBV?$allocator@G@1@@Z";
        const PrivateImageImport dispatch_imports[]{
            {"msvcp60.dll",string8},{"msvcp60.dll",string16},{"msvcp90.dll",string8},{"msvcp90.dll",string16},
            {"msvcp60.dll",peek_byte},{"msvcp90.dll",peek_byte},{"msvcp100.dll",peek_byte},{"msvcp140.dll",peek_byte},
            {"msvcp60.dll",take_byte},{"msvcp90.dll",take_byte},{"msvcp100.dll",take_byte},{"msvcp140.dll",take_byte},
            {"msvcp60.dll",peek_wide},{"msvcp90.dll",peek_wide},{"msvcp100.dll",peek_wide},{"msvcp140.dll",peek_wide},
            {"msvcp60.dll",take_wide},{"msvcp90.dll",take_wide},{"msvcp100.dll",take_wide},{"msvcp140.dll",take_wide},
            {"msvcp100.dll",classify_byte},{"msvcp140.dll",classify_byte},
            {"msvcp100.dll",getloc},{"msvcp100.dll",x86_?"?_Decref@facet@locale@std@@QAEPAV123@XZ":"?_Decref@facet@locale@std@@QEAAPEAV123@XZ"},
            {"msvcp110.dll",getloc},{"msvcp120.dll",getloc},{"msvcp140.dll",getloc},
            {"msvcp140.dll",x86_?"?_Init@locale@std@@CAPAV_Locimp@12@_N@Z":"?_Init@locale@std@@CAPEAV_Locimp@12@_N@Z"},
            {"msvcp140.dll",narrow_put},{"msvcp140.dll",wide_put},{"ucrtbase.dll","_lock_locales"},{"ucrtbase.dll","_unlock_locales"},
            {"x64arm.msvc","LookupCtype"},{"x64arm.msvc","ThrowCtypeError"},{"x64arm.msvc","LookupFieldPunct"},
            {"x64arm.msvc","WithFieldGrouping"},{"x64arm.msvc","WithOutputGrouping"},{"x64arm.msvc","WithOutputStorage"},{"x64arm.msvc","ThrowFieldBadCast"},
            {"msvcp60.dll",narrow_put},{"msvcp60.dll",wide_put},{"msvcp90.dll",narrow_put},{"msvcp90.dll",wide_put},
            {"msvcp100.dll",narrow_put},{"msvcp100.dll",wide_put},{"msvcp90.dll","_Mbrtowc",true},{"msvcp90.dll","_Wcrtomb",true},
            {"msvcrt.dll","btowc"},{"msvcrt.dll","wctob"},{"msvcrt.dll","_errno"},{"msvcrt.dll","free"},{"msvcrt.dll","localeconv"},{"msvcp90.dll","?_Xlen@_String_base@std@@SAXXZ"}
        };
        initialize_guest_image(msvcp_numeric_dispatch::image_address(x86_),
            x86_?std::span<const std::uint8_t>{msvcp_facet_dispatch::image_x86}:std::span<const std::uint8_t>{msvcp_facet_dispatch::image_x64},
            u"[guest-msvcp-facet-dispatch]",{},dispatch_imports,msvcp_numeric_dispatch::image_slots);
        const PrivateImageImport array_imports[]{
            {"COMCTL32.dll","PropertySheetW"},{"ole32.dll","CoCreateInstance"},{"ole32.dll","CoTaskMemFree"},
            {"ole32.dll","StringFromGUID2"},{"ADVAPI32.dll","RegGetValueW"},
            {"KERNEL32.dll","GetLastError"},{"KERNEL32.dll","MulDiv"},{"KERNEL32.dll","lstrcpyW"},{"KERNEL32.dll","lstrlenW"},
            {"USER32.dll","GetClientRect"},{"USER32.dll","GetDialogBaseUnits"},{"USER32.dll","GetParent"},
            {"USER32.dll","CreatePopupMenu"},{"USER32.dll","DestroyMenu"},{"USER32.dll","GetMenuItemCount"},
            {"USER32.dll","InsertMenuW"},{"USER32.dll","ModifyMenuW"},{"KERNEL32.dll","MultiByteToWideChar"},
            {"USER32.dll","IsChild"},{"USER32.dll","IsDialogMessageA"},{"USER32.dll","IsDialogMessageW"},
            {"USER32.dll",x86_?"GetWindowLongW":"GetWindowLongPtrW"},{"USER32.dll","PostMessageW"},
            {"USER32.dll",x86_?"SetWindowLongW":"SetWindowLongPtrW"},{"USER32.dll","WinHelpW"},
            {"COMCTL32.dll","DPA_Create"},{"COMCTL32.dll","DPA_DeletePtr"},{"COMCTL32.dll","DPA_Destroy"},
            {"COMCTL32.dll","DPA_InsertPtr"},{"COMCTL32.dll","DPA_Sort"},{"COMCTL32.dll","DSA_Create"},
            {"COMCTL32.dll","DSA_Destroy"},{"COMCTL32.dll","DSA_SetItem"},
            {"COMCTL32.dll","GetMUILanguage"},{"KERNEL32.dll","GetThreadUILanguage"},
            {"USER32.dll","IsWindow"},{"USER32.dll","LoadStringW"},{"USER32.dll","SendMessageW"},
            {"KERNEL32.dll","LocalAlloc"},{"KERNEL32.dll","LocalFree"},{"KERNEL32.dll","LocalReAlloc"},{"KERNEL32.dll","LocalSize"}};
        initialize_guest_image(callback_return_.value+comctl_array_offset,x86_?std::span<const std::uint8_t>{comctl_array::image_x86}:
            std::span<const std::uint8_t>{comctl_array::image_x64},u"[guest-comctl-array]",{},array_imports);
        const PrivateImageImport mcb_imports[]{
            {"ntoskrnl.exe","ExAllocatePoolWithTag"},{"ntoskrnl.exe","ExFreePoolWithTag"},{x86_?"NTDLL.dll":"ntdll.dll","RtlRaiseStatus"},
            {"KERNEL32.dll","AcquireSRWLockExclusive"},{"KERNEL32.dll","ReleaseSRWLockExclusive"}};
        initialize_guest_image(fsrtl_mcb::image_address(x86_),x86_?std::span<const std::uint8_t>{fsrtl_mcb::image_x86}:
            std::span<const std::uint8_t>{fsrtl_mcb::image_x64},u"[guest-fsrtl-mcb]",{},mcb_imports);
        const PrivateImageImport buffer_imports[]{
            {x86_?"NTDLL.dll":"ntdll.dll","RtlRaiseStatus"},
            {"ntoskrnl.exe","ExAllocatePoolWithTag"},{"ntoskrnl.exe","ExFreePoolWithTag"},{"ntoskrnl.exe","MmBuildMdlForNonPagedPool"},{"ntoskrnl.exe","MmMapLockedPagesSpecifyCache"},{"ntoskrnl.exe","MmUnmapLockedPages"},
            {"KERNEL32.dll","AcquireSRWLockExclusive"},{"KERNEL32.dll","ReleaseSRWLockExclusive"}};
        initialize_guest_image(ndis_buffers::image_address(x86_),x86_?std::span<const std::uint8_t>{ndis_buffers::image_x86}:
            std::span<const std::uint8_t>{ndis_buffers::image_x64},u"[guest-ndis-buffers]",{},buffer_imports,1,"ndis_buffer_state");
        static constexpr PrivateImageImport range_imports[]{
            {"ntoskrnl.exe","ExAllocatePoolWithTag"},{"ntoskrnl.exe","ExFreePoolWithTag"}};
        initialize_guest_image(rtl_range::image_address(x86_),x86_?std::span<const std::uint8_t>{rtl_range::image_x86}:
            std::span<const std::uint8_t>{rtl_range::image_x64},u"[guest-rtl-range]",{},range_imports);
        const auto* shell_scan_setting=std::getenv("X64ARM_GUEST_SHELL_STRINGS");
        const auto* sdb_setting=std::getenv("X64ARM_GUEST_APPHELP_SDB");
        if((!sdb_setting || std::string_view(sdb_setting)!="0") && trace_services_.empty() && !startup_profile::enabled()){
            static constexpr PrivateImageImport sdb_imports[]={{"KERNEL32.dll","CompareStringOrdinal"}};
            initialize_guest_image(apphelp_sdb_base(x86_),x86_?std::span<const std::uint8_t>{apphelp_sdb::image_x86}:
                                  std::span<const std::uint8_t>{apphelp_sdb::image_x64},u"[guest-apphelp-sdb]",{},sdb_imports);
        }
        if((!shell_scan_setting || std::string_view(shell_scan_setting)!="0") && trace_services_.empty() && !startup_profile::enabled()){
            static constexpr PrivateImageImport scan_imports[]{
                {"KERNEL32.dll","IsDBCSLeadByte"},{"SHELL32.dll","Int64ToString",true},
                {"SHLWAPI.dll","StrChrA",true},{"SHLWAPI.dll","StrChrIA",true},{"SHLWAPI.dll","StrChrIW",true},
                {"SHLWAPI.dll","StrRChrA",true},{"SHLWAPI.dll","StrRChrIA",true},{"SHLWAPI.dll","StrRChrIW",true},
                {"SHLWAPI.dll","StrCSpnA",true},{"SHLWAPI.dll","StrCSpnIA",true},{"SHLWAPI.dll","StrCSpnIW",true}
            };
            initialize_guest_image(shell_scan::image_address(x86_),x86_?std::span<const std::uint8_t>{shell_scan::image_x86}:
                std::span<const std::uint8_t>{shell_scan::image_x64},u"[guest-shell-strings]",{},scan_imports);
        }
        // 帶 filter 的慢路徑也會將客體回呼交給同一份唯讀 ICU 常式。
        static constexpr std::array property_imports{PrivateImageImport{"icu.dll","u_getIntPropertyValue",true}};
        initialize_guest_image(icu_trie::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_trie::image_x86}:
            std::span<const std::uint8_t>{icu_trie::image_x64},u"[guest-icu-trie]",{},property_imports);
        initialize_guest_image(icu_string::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_string::image_x86}:
            std::span<const std::uint8_t>{icu_string::image_x64},u"[guest-icu-string]");
        initialize_guest_image(icu_text::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_text::image_x86}:
            std::span<const std::uint8_t>{icu_text::image_x64},u"[guest-icu-text]",icu_text::heap_imports);
        initialize_guest_image(icu_case::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_case::image_x86}:
            std::span<const std::uint8_t>{icu_case::image_x64},u"[guest-icu-case]",icu_text::heap_imports);
        initialize_guest_image(icu_normalization::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_normalization::image_x86}:
            std::span<const std::uint8_t>{icu_normalization::image_x64},u"[guest-icu-normalization]");
        const auto converter_base=icu_converter_catalog::image_address(x86_);
        initialize_guest_image(converter_base,
            x86_?std::span<const std::uint8_t>{icu_converter_catalog::image_x86}:std::span<const std::uint8_t>{icu_converter_catalog::image_x64},
            u"[guest-icu-converter-catalog]",icu_enumeration::heap_imports,{},icu_converter_catalog::image_slots,"x64arm_default_converter");
        {
            icu_default_converter::View view{};
#define ICU_DEFAULT_FAST(name,count) view.fallback[static_cast<unsigned>(icu_default_converter::Function::name)]=host_service_stub("icu.dll",#name).value;
#define ICU_DEFAULT_API(name,count)
#include "icu_default_converter_services.inc"
#undef ICU_DEFAULT_API
#undef ICU_DEFAULT_FAST
            if(std::ranges::find(view.fallback,0)!=std::end(view.fallback))
                throw std::logic_error("ICU 預設轉碼器缺少宿主入口");
            const auto rva=runtime_.builtin_images.at(converter_base).export_names.at("x64arm_default_converter");
            memory.write(GuestAddress{converter_base+rva},{reinterpret_cast<const std::uint8_t*>(&view),sizeof(view)});
        }
        initialize_guest_image(icu_enumeration::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_enumeration::image_x86}:
            std::span<const std::uint8_t>{icu_enumeration::image_x64},u"[guest-icu-enumeration]",icu_enumeration::heap_imports);
        initialize_guest_image(icu_locale::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_locale::image_x86}:
            std::span<const std::uint8_t>{icu_locale::image_x64},u"[guest-icu-locale]");
        initialize_guest_image(icu_currency::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_currency::image_x86}:
            std::span<const std::uint8_t>{icu_currency::image_x64},u"[guest-icu-currency]");
        initialize_guest_image(icu_calendar::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_calendar::image_x86}:
            std::span<const std::uint8_t>{icu_calendar::image_x64},u"[guest-icu-calendar]");
        initialize_guest_image(icu_date_pattern::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_date_pattern::image_x86}:
            std::span<const std::uint8_t>{icu_date_pattern::image_x64},u"[guest-icu-date-pattern]");
        initialize_guest_image(icu_number::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_number::image_x86}:
            std::span<const std::uint8_t>{icu_number::image_x64},u"[guest-icu-number]");
        initialize_guest_image(icu_date_format::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_date_format::image_x86}:
            std::span<const std::uint8_t>{icu_date_format::image_x64},u"[guest-icu-date-format]");
        initialize_guest_image(icu_formatted::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_formatted::image_x86}:
            std::span<const std::uint8_t>{icu_formatted::image_x64},u"[guest-icu-formatted]");
        const PrivateImageImport complex_imports[]={{"x64arm.msvc","DecodeIeeeSimd"}};
        initialize_guest_image(crt_complex::image_address(x86_),x86_?std::span<const std::uint8_t>{crt_complex::image_x86}:
            std::span<const std::uint8_t>{crt_complex::image_x64},u"[guest-crt-complex]",{},complex_imports);
        static constexpr PrivateImageImport output_imports[]{
            {"KERNEL32.dll","GetCurrentPackageId"},{"KERNEL32.dll","IsBadCodePtr"},
            {"KERNEL32.dll","IsBadReadPtr"},{"KERNEL32.dll","IsBadWritePtr"},
            {"KERNEL32.dll","Sleep"},{"KERNEL32.dll","GetProcessHeap"},{"KERNEL32.dll","HeapAlloc"},
            {"ucrtbase.dll","_set_errno"},{"ucrtbase.dll","_invalid_parameter_noinfo"},
            {"ucrtbase.dll","__stdio_common_vsprintf"},{"ucrtbase.dll","__stdio_common_vswprintf"},
            {"ucrtbase.dll","__stdio_common_vsprintf_s"},{"ucrtbase.dll","__stdio_common_vswprintf_s"},
            {"ucrtbase.dll","__stdio_common_vsnprintf_s"},{"ucrtbase.dll","__stdio_common_vsnwprintf_s"}};
        std::vector<PrivateImageImport> format_imports(std::begin(output_imports),std::end(output_imports));
        if(x86_){
            for(const auto name:{"HeapReAlloc","HeapFree","HeapSize","HeapValidate","OutputDebugStringA","DebugBreak","WriteFile"})
                format_imports.push_back({"KERNEL32.dll",name});
            format_imports.push_back({"USER32.dll","MessageBoxA"});
            for(const auto name:{"_lock","_unlock","_snprintf","_get_osfhandle","abort","_tempnam","_wtempnam","tmpnam","_wtmpnam","free"})format_imports.push_back({"msvcrt.dll",name});
        }
        initialize_guest_image(crt_output_format::image_address(x86_),x86_?std::span<const std::uint8_t>{crt_output_format::image_x86}:
            std::span<const std::uint8_t>{crt_output_format::image_x64},u"[guest-crt-output-format]",{},format_imports,1,"output_flags");
        {
            const auto base=crt_output_format::image_address(x86_);
            const auto& image=runtime_.builtin_images.at(base);
            const auto table=base+image.export_names.at("retry_heaps");
            const std::uint8_t width=x86_?4:8;
            // 順序與客體 RetryHeap 相符。保留該版 CRT 的 new-handler 與正常 heap 快路徑。
            constexpr std::array allocators{"malloc","calloc","realloc","_recalloc"};
            for(const auto& owner:crt_output_format::providers){
                if(!owner.index)continue;
                for(std::size_t i=0;i<allocators.size();++i){
                    const auto target=resolve_service(owner.module,allocators[i],true);
                    memory.store(GuestAddress{table+(owner.index*allocators.size()+i)*width},static_cast<std::uint8_t>(width*8),target.value);
                }
            }
        }
        if(x86_){
            const auto base=crt_output_format::image_address(true);
            const auto& names=runtime_.builtin_images.at(base).export_names;
            for(const auto& [cell,symbol]:{std::pair{"debug_break_cell","_crtBreakAlloc"},std::pair{"debug_flag_cell","_crtDbgFlag"},std::pair{"debug_assert_cell","_crtAssertBusy"}}){
                const auto pointer=static_cast<std::uint32_t>(builtin_constant_address("msvcrtd.dll",symbol).value);
                if(!pointer)throw std::logic_error("偵錯 CRT 缺少可寫控制資料");
                memory.initialize_readonly(GuestAddress{base+names.at(cell)},std::bit_cast<std::array<std::uint8_t,4>>(pointer));
            }
        }
        const PrivateImageImport search_imports[]={
            {"KERNEL32.dll","RaiseException"},
            {"ucrtbase.dll","free"},{"ucrtbase.dll","memcpy"},{"ucrtbase.dll","_set_errno"},{"ucrtbase.dll","_invalid_parameter_noinfo"},
            {"ucrtbase.dll","__current_exception"},{"x64arm.msvc","GuardTerminationHandler"},{"ucrtbase.dll","memmove"},
            {"x64arm.msvc","CallExceptionDestructor"},{"x64arm.msvc","GuardCatchConstruction"},{"ucrtbase.dll","abort"},
            {x86_?"NTDLL.dll":"ntdll.dll",x86_?"RtlUnwind":"RtlPcToFileHeader"},{"ucrtbase.dll","__C_specific_handler"},{"ntdll.dll","RtlUnwindEx"}};
        initialize_guest_image(crt_search::image_address(x86_),x86_?std::span<const std::uint8_t>{crt_search::image_x86}:
            std::span<const std::uint8_t>{crt_search::image_x64},u"[guest-crt-search]",{},
            std::span{search_imports}.first(std::size(search_imports)-(x86_?2:0)),1,"frame0NlgSites");
        if(trace_services_.empty() && !startup_profile::enabled()){
            const auto* rtl_setting=std::getenv("X64ARM_GUEST_RTL_INTEGER");
            if(x86_ && (!rtl_setting || std::string_view(rtl_setting)!="0")){
                static constexpr PrivateImageImport slow_division[]={
                    {"NTDLL.dll","RtlEnlargedUnsignedDivide",true},{"NTDLL.dll","RtlExtendedLargeIntegerDivide",true},
                    {"NTDLL.dll","RtlLargeIntegerDivide",true},{"ucrtbase.dll","div",true},{"ucrtbase.dll","lldiv",true}};
                initialize_guest_image(rtl_integer_base,rtl_large_integer::image_x86,u"[guest-rtl-integer]",{},slow_division);
            }
            const auto* crt_setting=std::getenv("X64ARM_GUEST_CRT_ALGORITHMS");
            const auto* text_setting=std::getenv("X64ARM_GUEST_CRT_TEXT");
            if(x86_ && (!crt_setting || std::string_view(crt_setting)!="0") && (!text_setting || std::string_view(text_setting)!="0")){
                static constexpr PrivateImageImport imports[]={
                    {"NTDLL.dll","RtlExtendedLargeIntegerDivide"},{"ucrtbase.dll","_set_errno"},{"ucrtbase.dll","_invalid_parameter_noinfo"},
                    {"ucrtbase.dll","_isspace_l"},{"ucrtbase.dll","_iswspace_l"}};
                // Win32 以完整 PE 載入，將同一段 CRT gateway 向上對齊到 64 KiB。
                constexpr auto stride=windows_address_layout::module_stride;
                constexpr auto offset=(windows_address_layout::crt_algorithms_offset+stride-1)&~(stride-1);
                static_assert(offset+stride<=d3d9_formats::image_offset);
                const auto base=callback_return_.value+offset;
                initialize_guest_image(base,crt_integer_text::image_x86,u"[guest-crt]",{},imports);
                // 兩種位寬共用 CRT 客體映像的查找與例外查詢。映射仍由 GuestMemory 持有。
                auto image=runtime_.builtin_images.extract(base);
                guest_crt_algorithms_=std::move(image.mapped());
            }
            static const bool mbc_lowering=[] {
                const auto* enabled=std::getenv("X64ARM_GUEST_CRT_MBC");
                return !enabled || std::string_view(enabled)!="0";
            }();
            if(mbc_lowering){
                static constexpr PrivateImageImport mbc_imports[]={
                    {"ucrtbase.dll","_errno"},{"ucrtbase.dll","_set_errno"},{"ucrtbase.dll","_invalid_parameter_noinfo"}};
                const auto base=windows_address_layout::private_code_address(memory.execution_mode(),12);
                initialize_guest_image(base,x86_?std::span<const std::uint8_t>{crt_mbc::image_x86}:
                    std::span<const std::uint8_t>{crt_mbc::image_x64},u"[guest-crt-mbc]",{},mbc_imports);
            }
            if(x86_ && crtdll_text::resident_enabled()){
                initialize_guest_image(crtdll_text::image_address,std::span<const std::uint8_t>{crtdll_text::image_x86},
                    u"[guest-crtdll-text]");
            }
            if(hid_arrays_lowering)
                initialize_guest_image(callback_return_.value+hid_arrays_offset,x86_?std::span<const std::uint8_t>{hid_arrays::image_x86}:
                    std::span<const std::uint8_t>{hid_arrays::image_x64},u"[guest-hid-arrays]");
            if(usb_descriptors_lowering)
                initialize_guest_image(callback_return_.value+usb_descriptors_offset,x86_?std::span<const std::uint8_t>{usb_descriptors::image_x86}:
                    std::span<const std::uint8_t>{usb_descriptors::image_x64},u"[guest-usb-descriptors]");
            if(icu_character_lowering)
                initialize_guest_image(callback_return_.value+icu_character_offset,x86_?std::span<const std::uint8_t>{icu_character::image_x86}:
                    std::span<const std::uint8_t>{icu_character::image_x64},u"[guest-icu-character]");
        }
        initialize_guest_image(msvcp_classic::image_address(x86_),x86_?std::span<const std::uint8_t>{msvcp_classic_locale::image_x86}:
            std::span<const std::uint8_t>{msvcp_classic_locale::image_x64},u"[guest-msvcp-classic-locale]");
        const auto io_base=msvcp_iostream::image_address(x86_);
        initialize_guest_image(io_base,x86_?std::span<const std::uint8_t>{msvcp_iostream::image_x86}:
            std::span<const std::uint8_t>{msvcp_iostream::image_x64},u"[guest-msvcp-iostream]",{}, {},msvcp_iostream::image_slots);
        const auto fstream_base=msvcp_filebuf::stream_image_address(x86_);
        initialize_guest_image(fstream_base,x86_?std::span<const std::uint8_t>{msvcp_fstream::image_x86}:
            std::span<const std::uint8_t>{msvcp_fstream::image_x64},u"[guest-msvcp-fstream]");
        const auto collate_base=msvcp_collate::image_address(x86_);
        initialize_guest_image(collate_base,x86_?std::span<const std::uint8_t>{msvcp_collate::image_x86}:
            std::span<const std::uint8_t>{msvcp_collate::image_x64},u"[guest-msvcp-collate]",{},{},1,"legacy_mbstate");
        static constexpr PrivateImageImport math_imports[]={{"ucrtbase.dll","cos"},{"ucrtbase.dll","pow"},{"ucrtbase.dll","sin"},{"ucrtbase.dll","tan"}};
        initialize_guest_image(msvcp_float::image_address(x86_),x86_?std::span<const std::uint8_t>{msvcp_float_parts::image_x86}:
            std::span<const std::uint8_t>{msvcp_float_parts::image_x64},u"[guest-msvcp-float-parts]",{},math_imports);
        const auto money_base=msvcp_numeric_lifetime::money_image_address(x86_);
        initialize_guest_image(money_base,x86_?std::span<const std::uint8_t>{msvcp_money_io::image_x86}:
            std::span<const std::uint8_t>{msvcp_money_io::image_x64},u"[guest-msvcp-money-io]");
        const auto life_base=msvcp_numeric_lifetime::image_address(x86_);
        const PrivateImageImport money_output_imports[]{{"msvcp90.dll",narrow_put},{"msvcp90.dll",wide_put},
            {"ucrtbase.dll","_invalid_parameter_noinfo",true,"crt"}};
        initialize_guest_image(life_base,x86_?std::span<const std::uint8_t>{msvcp_numeric_lifetime::image_x86}:
            std::span<const std::uint8_t>{msvcp_numeric_lifetime::image_x64},u"[guest-msvcp-numeric-lifetime]",{},money_output_imports);
        const auto base_put=msvcp_numeric_dispatch::base_image_address(x86_);
        const PrivateImageImport divide[]{{"NTDLL.dll","RtlExtendedLargeIntegerDivide"}};
        initialize_guest_image(base_put,x86_?std::span<const std::uint8_t>{msvcp_num_base::image_x86}:
            std::span<const std::uint8_t>{msvcp_num_base::image_x64},u"[guest-msvcp-num-base]",{},
            std::span(divide).first(x86_?1U:0U));
        const auto& base_exports=runtime_.builtin_images.at(base_put).export_names;
        const auto field_base=msvcp_numeric_dispatch::image_address(x86_);
        const auto bind_value=[&](std::string_view table,unsigned index,std::uint64_t value){
            const auto bytes=std::bit_cast<std::array<std::uint8_t,8>>(value);
            const unsigned width=x86_?4:8;
            memory.initialize_readonly(GuestAddress{base_put+base_exports.at(std::string(table))+index*width},std::span(bytes).first(width));
        };
        const auto classic_base=msvcp_classic::image_address(x86_);
        const auto lookup_table=classic_base+runtime_.builtin_images.at(classic_base).export_names.at("file_codecvt_lookup");
        const unsigned lookup_width=x86_?4:8;
        for(unsigned row=0;row<=msvcp_cvt_links::owners.size();++row){
            if(!x86_ && (row==1 || row==2))continue;
            const auto target=row==msvcp_cvt_links::owners.size()?base_put+base_exports.at("init_file_codecvt"):
                host_service_stub(msvcp_cvt_links::lookup,msvcp_cvt_links::owners[row]).value;
            if(!target)throw std::logic_error("缺少 filebuf 的轉碼語系服務");
            const auto bytes=std::bit_cast<std::array<std::uint8_t,8>>(target);
            memory.initialize_readonly(GuestAddress{lookup_table+row*lookup_width},std::span(bytes).first(lookup_width));
        }
        // C locale 直接在客體轉換，其他碼頁由同版面慢路徑存取宿主編碼器。
        constexpr msvcp_legacy_cvt::Op codecvt_ops[]{msvcp_legacy_cvt::Op::In,msvcp_legacy_cvt::Op::Out,
            msvcp_legacy_cvt::Op::Length,msvcp_legacy_cvt::Op::Length,msvcp_legacy_cvt::Op::Unshift};
        for(unsigned i=0;i<std::size(codecvt_ops);++i){
            const unsigned ver=i==3?60:90;
            const auto e=std::ranges::find_if(msvcp_legacy_cvt::entries,[&](const auto& item){
                return item.op==codecvt_ops[i] && item.kind==msvcp_legacy_cvt::Kind::Ushort && msvcp_legacy_cvt::supports(item,ver);
            });
            if(e==std::end(msvcp_legacy_cvt::entries))throw std::logic_error("缺少寬字元轉換描述");
            const auto target=host_service_stub(ver==60?"msvcp60.dll":"msvcp90.dll",x86_?e->win32:e->win64);
            if(!target.value)throw std::logic_error("缺少寬字元轉換宿主服務");
            bind_value("wide_codecvt_services",i,target.value);
        }
        bind_value("wide_codecvt_services",5,resolve("msvcrt.dll","_errno").value);
        constexpr unsigned facet_ids=std::size(msvcp_cvt_links::ids);
        for(unsigned row=0;row<2;++row)for(unsigned i=0;i<facet_ids;++i){
            const auto cell=builtin_constant_address(row?"msvcp90.dll":"msvcp80.dll",msvcp_cvt_links::ids[i].cell);
            if(!cell.value)throw std::logic_error("找不到 CRT 自有的 locale::id");
            bind_value("legacy_facet_ids",row*facet_ids+i,cell.value);
        }
        const auto stream_base=msvcp90_string::image_address(x86_);
        const auto file_io_table=classic_base+runtime_.builtin_images.at(classic_base).export_names.at("file_buffering");
        const auto input_table=classic_base+runtime_.builtin_images.at(classic_base).export_names.at("file_input_services");
        const auto bind_file_service=[&](std::uint64_t table,unsigned index,GuestAddress target){
            if(!target.value)throw std::logic_error("缺少檔案串流的緩衝區服務");
            const auto bytes=std::bit_cast<std::array<std::uint8_t,8>>(target.value);
            memory.initialize_readonly(GuestAddress{table+index*lookup_width},std::span(bytes).first(lookup_width));
        };
        const auto search_base=crt_search::image_address(x86_);
        const auto numeric_base=crt_complex::image_address(x86_);
        const auto allocator_base=crt_output_format::image_address(x86_);
        const auto& allocation_exports=runtime_.builtin_images.at(allocator_base).export_names;
        bind_file_service(allocator_base+allocation_exports.at("cppNewFailure"),0,
                          host_service_stub("x64arm.msvc","ThrowCppAllocationFailure"));
        const auto type_info_services=search_base+runtime_.builtin_images.at(search_base).export_names.at("typeInfoServices");
        bind_file_service(type_info_services,0,host_service_stub("msvcr80.dll",crt_legacy_type_info::name_base.symbol(x86_)));
        bind_file_service(type_info_services,1,host_service_stub("msvcr80.dll",crt_legacy_type_info::destructor.symbol(x86_)));
        const auto simd_filters=search_base+runtime_.builtin_images.at(search_base).export_names.at("frameSimdFilter");
        bind_file_service(simd_filters,0,
                          GuestAddress{numeric_base+runtime_.builtin_images.at(numeric_base).export_names.at("frameFilterSimd")});
        bind_file_service(simd_filters,1,
                          GuestAddress{numeric_base+runtime_.builtin_images.at(numeric_base).export_names.at("frameFilterSimd90")});
        const auto sto_base=msvcp_float::image_address(x86_);
        const auto exact=sto_base+runtime_.builtin_images.at(sto_base).export_names.at("xp_exact_service");
        bind_file_service(exact,0,host_service_stub("internal-msvcp-expansion","Compute"));
        const auto float_table=sto_base+runtime_.builtin_images.at(sto_base).export_names.at("ucrt_float_services");
        unsigned float_slot=0;
#define UCRT_MATH(name) bind_file_service(float_table,float_slot++,resolve("crt",#name));
#include "ucrt_float_bindings.inc"
#undef UCRT_MATH
        const auto sto_table=sto_base+runtime_.builtin_images.at(sto_base).export_names.at("sto_field_services");
        unsigned sto_slot=0;
        for(const auto name:{"FieldCharacter","ConvertSingle","ConvertDouble"})
            bind_file_service(sto_table,sto_slot++,host_service_stub("internal-msvcp-sto",name));
        if(x86_)bind_file_service(sto_table,3,resolve("ntdll.dll","RtlExtendedLargeIntegerDivide"));
        bind_file_service(sto_table,4,resolve("ucrtbase.dll","_set_errno"));
        const auto pad_bindings=money_base+runtime_.builtin_images.at(money_base).export_names.at("pad_services");
        unsigned pad_index=0;
        for(const char* provider:{"msvcp110.dll","msvcp120.dll"}){
            bind_file_service(pad_bindings,pad_index++,builtin_constant_address(provider,msvcp_launch::table));
            for(const auto name:msvcp_launch::services)
                bind_file_service(pad_bindings,pad_index++,resolve(provider,name));
        }
        const auto& money_exports=runtime_.builtin_images.at(money_base).export_names;
        const auto money_bind=[&](const char* name,unsigned index,GuestAddress target){
            bind_file_service(money_base+money_exports.at(name),index,target);
        };
        money_bind("money_scope",0,host_service_stub("x64arm.msvc","WithMoneyOutput"));
        money_bind("money_input_scope",0,host_service_stub("x64arm.msvc","WithMoneyInput"));
        money_bind("random_logs",0,resolve("crt","logf"));
        money_bind("random_logs",1,resolve("crt","log"));
        money_bind("money_errno",0,resolve("crt","_errno"));
        money_bind("money_narrow",0,resolve("msvcrt.dll","wctob"));
        for(unsigned row=0;row<5;++row){
            const auto ver=msvcp_numeric_lifetime::versions[row];
            if(!x86_ && (ver==70 || ver==71))continue;
            money_bind("money_parse",row,resolve("msvcp"+std::to_string(ver)+".dll",ver<80?"_Stold":"_Stoldx"));
        }
        const auto& money_string_exports=runtime_.builtin_images.at(collate_base).export_names;
        static constexpr const char* money_runtime[]{"msvcp60.dll","msvcp90.dll","msvcp140.dll"};
        for(unsigned row=0;row<std::size(money_runtime);++row){
            const auto dll=money_runtime[row];
            const auto& legacy_strings=runtime_.builtin_images.at(stream_base).export_names;
            for(unsigned wide=0;wide<2;++wide){
                const unsigned at=2*row+wide;
                money_bind("money_buffer_read",2*at,resolve(dll,wide?peek_wide:peek_byte));
                money_bind("money_buffer_read",2*at+1,resolve(dll,wide?take_wide:take_byte));
                if(row<2){
                    for(unsigned i=0;i<msvcp_money::field_methods.size();++i){
                        const auto operation=msvcp_money::string_method(!row,wide,msvcp_money::field_methods[i]);
                        money_bind("money_strings",4*at+i,GuestAddress{stream_base+legacy_strings.at(operation)});
                    }
                }else{
                    const char* const methods[]{wide?"modern_mp_init_wide":"modern_mp_init_narrow",
                        wide?"modern_mp_destroy_wide":"modern_mp_destroy_narrow",
                        wide?"modern_mp_resize_wide":"modern_mp_resize_narrow","modern_mp_swap"};
                    for(unsigned i=0;i<std::size(methods);++i)
                        money_bind("money_strings",4*at+i,GuestAddress{collate_base+money_string_exports.at(methods[i])});
                }
            }
        }
        money_bind("money_locale_lock",0,resolve("crt","_lock_locales"));
        money_bind("money_locale_lock",1,resolve("crt","_unlock_locales"));
        money_bind("money_ctype",0,host_service_stub("x64arm.msvc","LookupMoneyCtype"));
        money_bind("money_modern_ctype",0,host_service_stub("x64arm.msvc","LookupCtype"));
        money_bind("money_ctype_error",0,host_service_stub("x64arm.msvc","ThrowCtypeError"));
        money_bind("money_bad_cast",0,host_service_stub("x64arm.msvc","ThrowFieldBadCast"));
        money_bind("money_create",0,host_service_stub("x64arm.msvc","CreateNumericFacet"));
        money_bind("money_printf",0,resolve("ucrtbase.dll","__stdio_common_vsprintf"));
        money_bind("money_length_error",0,resolve("msvcp90.dll","?_Xlen@_String_base@std@@SAXXZ"));
        const auto& ctype_entries=runtime_.builtin_images.at(lockit_base).export_names;
        money_bind("money_byte_is",0,GuestAddress{lockit_base+ctype_entries.at("guest_ctype_is_old")});
        money_bind("money_default_wide_is",0,GuestAddress{lockit_base+ctype_entries.at("guest_ctype_do_is")});
        for(unsigned i=0;i<std::size(money_runtime);++i){
            const auto dll=money_runtime[i];
            money_bind("money_write",2*i,resolve(dll,narrow_put));
            money_bind("money_write",2*i+1,resolve(dll,wide_put));
        }
        for(unsigned row=2;row<5;++row)if(x86_ || row!=2)
            money_bind("money_cvt",row,resolve("msvcp"+std::to_string(msvcp_numeric_lifetime::versions[row])+".dll","_Getcvt"));
        const auto& life_exports=runtime_.builtin_images.at(life_base).export_names;
        const auto& coll_exports=runtime_.builtin_images.at(collate_base).export_names;
        const auto coll_bind=[&](const char* target,unsigned index,GuestAddress value){
            bind_file_service(collate_base+coll_exports.at(target),index,value);
        };
        for(unsigned row=0;row<5;++row){
            const auto ver=msvcp_numeric_lifetime::versions[row];
            if(!x86_ && (ver==70 || ver==71))continue;
            const auto dll="msvcp"+std::to_string(ver)+".dll";
            coll_bind("coll_snapshot",row,resolve(dll,"_Getcoll"));
            if(ver<80)continue;
            coll_bind("coll_locinfo",2*(row-3),resolve(dll,x86_?"??0_Locinfo@std@@QAE@PBD@Z":"??0_Locinfo@std@@QEAA@PEBD@Z"));
            coll_bind("coll_locinfo",2*(row-3)+1,resolve(dll,x86_?"??1_Locinfo@std@@QAE@XZ":"??1_Locinfo@std@@QEAA@XZ"));
        }
        for(unsigned modern=0;modern<2;++modern)for(unsigned wide=0;wide<2;++wide)for(unsigned op=0;op<3;++op){
            const auto method=msvcp_money::string_method(!modern,wide,msvcp_money::collate_methods[op]);
            coll_bind("coll_strings",(2*modern+wide)*3+op,GuestAddress{stream_base+runtime_.builtin_images.at(stream_base).export_names.at(method)});
        }
        for(unsigned wide=0;wide<2;++wide){
            coll_bind("coll_nls",2*wide,resolve("msvcp90.dll",wide?"_Wcscoll":"_Strcoll"));
            coll_bind("coll_nls",2*wide+1,resolve("msvcp90.dll",wide?"_Wcsxfrm":"_Strxfrm"));
            // VC11 以後共用含語系名稱的 _Collvec。
            coll_bind("modern_coll_nls",2*wide,resolve("msvcp120.dll",wide?"_Wcscoll":"_Strcoll"));
            coll_bind("modern_coll_nls",2*wide+1,resolve("msvcp120.dll",wide?"_Wcsxfrm":"_Strxfrm"));
        }
        coll_bind("modern_coll_allocate",0,resolve("crt","malloc"));
        coll_bind("modern_coll_bad_alloc",0,resolve("msvcp120.dll","?_Xbad_alloc@std@@YAXXZ"));
        constexpr const char* conversion_dlls[]{"msvcp90.dll","msvcp120.dll","msvcp140.dll"};
        for(unsigned version_index=0;version_index<std::size(conversion_dlls);++version_index){
            coll_bind("coll_conversion_hosts",2*version_index,host_service_stub(conversion_dlls[version_index],"_Mbrtowc"));
            coll_bind("coll_conversion_hosts",2*version_index+1,host_service_stub(conversion_dlls[version_index],"_Wcrtomb"));
        }
        coll_bind("legacy_mb_services",0,resolve("msvcp60.dll","_Getcvt"));
        coll_bind("legacy_mb_services",1,resolve("crt","towupper"));
        coll_bind("legacy_mb_services",2,resolve("crt","towlower"));
        coll_bind("coll_create",0,host_service_stub("x64arm.msvc","CreateNumericFacet"));
        coll_bind("coll_free",0,resolve("crt","free"));
        coll_bind("coll_length",0,resolve("msvcp90.dll","?_Xlen@_String_base@std@@SAXXZ"));
        bind_file_service(life_base+life_exports.at("message_prepare"),0,host_service_stub("x64arm.msvc","PrepareMessageLabels"));
        for(unsigned modern=0;modern<2;++modern)for(unsigned wide=0;wide<2;++wide)for(unsigned op=0;op<2;++op){
            const auto method=msvcp_money::string_method(!modern,wide,msvcp_money::message_methods[op]);
            const auto target=stream_base+runtime_.builtin_images.at(stream_base).export_names.at(method);
            bind_file_service(life_base+life_exports.at("message_strings"),4*modern+2*wide+op,GuestAddress{target});
        }
        for(unsigned row=0;row<2;++row){
            const auto dll=row?"msvcp90.dll":"msvcp80.dll";
            bind_file_service(life_base+life_exports.at("message_locinfo"),2*row,
                resolve(dll,x86_?"??0_Locinfo@std@@QAE@PBD@Z":"??0_Locinfo@std@@QEAA@PEBD@Z"));
            bind_file_service(life_base+life_exports.at("message_locinfo"),2*row+1,
                resolve(dll,x86_?"??1_Locinfo@std@@QAE@XZ":"??1_Locinfo@std@@QEAA@XZ"));
        }
        bind_file_service(life_base+life_exports.at("read_cvt"),0,resolve("msvcp90.dll","_Getcvt"));
        bind_file_service(life_base+life_exports.at("prepare_money_punct"),0,host_service_stub("x64arm.msvc","PrepareMoneyPunctuation"));
        bind_file_service(life_base+life_exports.at("create_facet"),0,host_service_stub("x64arm.msvc","CreateNumericFacet"));
        bind_file_service(life_base+life_exports.at("release_storage"),0,resolve("crt","free"));
        const std::string_view input_crt[]{"fgetc","fgetwc","ungetc","ungetwc"};
        for(unsigned i=0;i<std::size(input_crt);++i)bind_file_service(input_table,i,resolve("crt",input_crt[i]));
        bind_file_service(input_table,4,host_service_stub("internal-msvcp-filebuf","ConvertInput"));
        const auto output_table=classic_base+runtime_.builtin_images.at(classic_base).export_names.at("file_output_services");
        bind_file_service(output_table,0,resolve("crt","fputc"));
        bind_file_service(output_table,1,resolve("crt","fputwc"));
        bind_file_service(output_table,2,resolve("crt","fwrite"));
        bind_file_service(output_table,3,host_service_stub("internal-msvcp-filebuf","WithOutputBuffer"));
        const auto attach_table=classic_base+runtime_.builtin_images.at(classic_base).export_names.at("file_attachment_services");
        bind_file_service(attach_table,0,resolve("msvcp90.dll",x86_?"?_Fiopen@std@@YAPAU_iobuf@@PBDHH@Z":"?_Fiopen@std@@YAPEAU_iobuf@@PEBDHH@Z"));
        bind_file_service(attach_table,1,resolve("msvcp90.dll",x86_?"?_Fiopen@std@@YAPAU_iobuf@@PB_WHH@Z":"?_Fiopen@std@@YAPEAU_iobuf@@PEB_WHH@Z"));
        bind_file_service(attach_table,2,resolve("crt","fclose"));
        bind_file_service(attach_table,3,host_service_stub("internal-msvcp-filebuf","FinishBeforeClose"));
        const auto& io_image=runtime_.builtin_images.at(io_base).export_names;
        const auto io_services=io_base+io_image.at("io_services");
        bind_file_service(io_base+io_image.at("num_input_real"),0,resolve("x64arm.msvc","ReadNumericField"));
        bind_file_service(io_base+io_image.at("num_input_field"),0,GuestAddress{field_base+runtime_.builtin_images.at(field_base).export_names.at("num_stream_integer")});
        bind_file_service(io_base+io_image.at("float_input_target"),0,GuestAddress{field_base+runtime_.builtin_images.at(field_base).export_names.at("num_float_field")});
        bind_file_service(io_base+io_image.at("io_free"),0,resolve("crt","free"));
        // 常駐入口可用時由客體初始化串流，條件不符再轉回 InitializeStream。
        const auto& stream_exports=runtime_.builtin_images.at(stream_base).export_names;
        const auto life=stream_exports.find(std::string(msvcp_stream_lifetime::initialize_routine));
        bind_file_service(io_base+io_image.at("io_initialize"),0,stream_exports.contains("typed_ios140_0_init") && life!=stream_exports.end()?
            GuestAddress{stream_base+life->second}:host_service_stub("x64arm.msvc","InitializeStream"));
        bind_file_service(io_base+io_image.at("io_copy_lists"),0,host_service_stub("x64arm.msvc","CopyStreamIos"));
        for(const auto& e:msvcp_iostream::entries()){
            if(!x86_ && (e.version==70 || e.version==71))continue;
            using Slot=msvcp_iostream::Slot;
            const auto index=msvcp_iostream::class_index(e.row,e.owner,e.kind)*static_cast<unsigned>(Slot::Count);
            const auto bind=[&](Slot slot,GuestAddress target){bind_file_service(io_services,index+static_cast<unsigned>(slot),target);};
            const auto unit=msvcp_basic_ios::units[e.kind];
            bind(Slot::Table,builtin_constant_address(e.dll,e.table));
            bind(Slot::Destroy,resolve(e.dll,msvcp_basic_ios::name(msvcp_basic_ios::Method::Destroy,e.kind,x86_)));
            bind(Slot::Default,resolve(e.dll,msvcp_basic_ios::name(msvcp_basic_ios::Method::Default,e.kind,x86_)));
            bind(Slot::Primary,builtin_constant_address(e.dll,msvcp_iostream::vbtable_name(e.owner,false,unit)));
            if(e.owner==msvcp_iostream::Owner::Both)
                bind(Slot::Secondary,builtin_constant_address(e.dll,msvcp_iostream::vbtable_name(e.owner,true,unit)));
            for(const auto& add:msvcp_ios_base::entries())if(e.dll==add.dll && add.win32==x86_ && add.method==msvcp_ios_base::Method::Add){
                bind(Slot::Add,resolve(e.dll,add.symbol));break;
            }
            const auto ios="?$basic_ios@"+std::string(unit)+"U?$char_traits@"+std::string(unit)+"@std@@@std@@";
            if(e.version==60){
                bind(Slot::Copy,resolve(e.dll,msvcp_basic_ios::name(msvcp_basic_ios::Method::Copy,e.kind,x86_)));
                bind(Slot::Assign,resolve(e.dll,"??4"+ios+(x86_?"QAEAAV01@ABV01@@Z":"QEAAAEAV01@AEBV01@@Z")));
            }
            if(e.version>=100)bind(Slot::Move,resolve(e.dll,"?move@"+ios+(x86_?"QAEX$$QAV12@@Z":"QEAAX$$QEAV12@@Z")));
        }
        const auto stream_members=fstream_base+runtime_.builtin_images.at(fstream_base).export_names.at("fstream_members");
        bind_file_service(stream_members,msvcp_fstream::raise_slot,host_service_stub("x64arm.msvc","RaiseIosFailure"));
        const auto life_table=fstream_base+runtime_.builtin_images.at(fstream_base).export_names.at("file_lifetime_members");
        bind_file_service(life_table,msvcp_fstream::destroy_slot,host_service_stub("internal-msvcp-filebuf","Destroy"));
        if(x86_){
            bind_file_service(life_table,msvcp_fstream::locale_ctor_slot,resolve("msvcp70.dll","??0locale@std@@QAE@XZ"));
            bind_file_service(life_table,msvcp_fstream::locale_dtor_slot,resolve("msvcp70.dll","??1locale@std@@QAE@XZ"));
        }
        const auto& file_exports=runtime_.builtin_images.at(classic_base).export_names;
        for(const auto& e:msvcp_filebuf::initializers())if(e.win32==x86_){
            using Life=msvcp_fstream::Life;
            const auto bind_life=[&](Life op,GuestAddress target){
                bind_file_service(life_table,msvcp_fstream::life_slot(e.row,e.kind,op),target);
            };
            const auto type="?$basic_streambuf@"+e.traits+"std@@";
            bind_life(Life::Base,resolve(e.dll,"??0"+type+(x86_?"IAE@XZ":"IEAA@XZ")));
            bind_life(Life::BaseDestroy,resolve(e.dll,"??1"+type+(x86_?"UAE@XZ":"UEAA@XZ")));
            bind_life(Life::Init,resolve(e.dll,e.symbol));
            bind_life(Life::Table,builtin_constant_address(e.dll,msvcp_filebuf::table_names[e.kind]));
            if(e.version==60){
                bind_file_service(life_table,msvcp_fstream::ios_assign_slot+e.kind,
                    resolve(e.dll,"??4?$basic_ios@"+e.traits+"std@@"+(x86_?"QAEAAV01@ABV01@@Z":"QEAAAEAV01@AEBV01@@Z")));
                bind_life(Life::BaseCopy,resolve(e.dll,"??0"+type+(x86_?"QAE@ABV01@@Z":"QEAA@AEBV01@@Z")));
                bind_life(Life::BaseAssign,resolve(e.dll,"??4"+type+(x86_?"QAEAAV01@ABV01@@Z":"QEAAAEAV01@AEBV01@@Z")));
            }
            const auto profile=std::to_string(e.version)+"_"+std::to_string(e.kind);
            const auto bind_member=[&](msvcp_fstream::Method op,const char* stem){
                bind_file_service(stream_members,msvcp_fstream::slot(e.row,e.kind,op),GuestAddress{classic_base+file_exports.at(stem+profile)});
            };
            using Method=msvcp_fstream::Method;
            bind_member(Method::Close,"file_close");bind_member(Method::Open,"file_open_a");
            if(e.version==60)bind_member(Method::Short,"file_open_short");
            if(e.version>=71)bind_member(Method::Shared,"file_open_a_share");
            if(e.version>=80){bind_member(Method::Wide,"file_open_w");bind_member(Method::WideShared,"file_open_w_share");}
        }
        const auto position_table=classic_base+runtime_.builtin_images.at(classic_base).export_names.at("file_position_services");
        bind_file_service(position_table,0,resolve("crt","_fseeki64"));
        bind_file_service(position_table,1,resolve("crt","fgetpos"));
        bind_file_service(position_table,2,resolve("crt","fsetpos"));
        bind_file_service(position_table,3,host_service_stub("internal-msvcp-filebuf","DecodedPosition"));
        bind_file_service(file_io_table,0,resolve("crt","setvbuf"));bind_file_service(file_io_table,1,resolve("crt","fflush"));
        const auto state_table=stream_base+runtime_.builtin_images.at(stream_base).export_names.at("fb_states");
        for(const auto& e:msvcp_filebuf::initializers())if(e.win32==x86_){
            bind_file_service(file_io_table,2+3*e.row+e.kind,resolve(e.dll,e.symbol));
            const auto address=builtin_constant_address(e.dll,e.cell);
            if(!address.value)throw std::logic_error("缺少 filebuf 初始轉碼狀態");
            const auto bytes=std::bit_cast<std::array<std::uint8_t,8>>(address.value);
            const unsigned width=x86_?4:8;
            memory.initialize_readonly(GuestAddress{state_table+(3*e.row+e.kind)*width},std::span(bytes).first(width));
        }
        const auto members_table=stream_base+runtime_.builtin_images.at(stream_base).export_names.at("ostream_members");
        for(const auto& e:msvcp_istream_manip::entries()){
            if(e.win32==x86_ && !e.resident.empty() && e.name[1]!='_' && e.method!=msvcp_istream_manip::Method::InputSuffix){
                const unsigned ver=msvcp_detail::stream_version(e.dll);
                const unsigned row=ver==140?8:ver==120?7:msvcp_ostream_manip::profile(ver);
                const unsigned slot=e.method==msvcp_istream_manip::Method::InputPrefix?0:
                    e.method==msvcp_istream_manip::Method::OutputPrefix?1:2;
                const auto table=stream_base+runtime_.builtin_images.at(stream_base).export_names.at("prefix_services");
                const auto slow=host_service_stub(e.dll,e.name);
                if(!slow.value)throw std::logic_error("缺少串流前置或收尾宿主服務");
                const auto bytes=std::bit_cast<std::array<std::uint8_t,8>>(slow.value);
                const unsigned width=x86_?4:8;
                memory.initialize_readonly(GuestAddress{table+((row*3+e.unit)*3+slot)*width},std::span(bytes).first(width));
            }
            if(e.win32!=x86_ || e.method!=msvcp_istream_manip::Method::EndLine)continue;
            const auto& put=msvcp_ostream_manip::member(e.unit,msvcp_ostream_manip::PutMember);
            const auto widen=msvcp_basic_ios::name(msvcp_basic_ios::Method::Widen,e.unit,x86_);
            const auto row=msvcp_ostream_manip::profile(msvcp_detail::stream_version(e.dll))*3+e.unit;
            const std::string_view members[]{x86_?put.x86:put.x64,e.flush,widen};
            const unsigned width=x86_?4U:8U;
            for(unsigned i=0;i<3;++i){
                const auto bytes=std::bit_cast<std::array<std::uint8_t,8>>(resolve(e.dll,members[i]).value);
                memory.initialize_readonly(GuestAddress{members_table+(3*row+i)*width},std::span(bytes).first(width));
            }
        }
        const auto bind_field=[&](std::string_view table,unsigned index,std::uint64_t owner,const std::string& name){
            bind_value(table,index,owner+runtime_.builtin_images.at(owner).export_names.at(name));
        };
        for(unsigned row=0;row<(x86_?std::size(legacy_decimal::providers):1);++row)
            bind_value("legacy_decimal_parsers",row,resolve_service(legacy_decimal::providers[row].crt,"strtod",true,false).value);
        bind_value("float_printf",0,resolve("ucrtbase.dll","__stdio_common_vsprintf").value);
        bind_field("bool_punct_lookup",0,field_base,"lookup_num_punct");
        bind_value("bool_with_name",0,resolve("x64arm.msvc","WithOutputName").value);
        constexpr unsigned profiles[]{
#define NUM_BASE_PROFILE(ver,row) ver,
#include "msvcp_num_base_profiles.inc"
#undef NUM_BASE_PROFILE
        };
        for(unsigned row=0;row<std::size(profiles);++row){
            const auto ver=profiles[row];
            if(!x86_ && (ver==70 || ver==71))continue;
            for(unsigned wide=0;wide<2;++wide){
                const auto prefix="npout"+std::to_string(ver)+(wide?"w_":"d_");
                bind_field("bool_stream_fields",row*4+wide*2,lockit_base,prefix+"span");
                bind_field("bool_stream_fields",row*4+wide*2+1,lockit_base,prefix+"repeat");
            }
            const auto module=std::ranges::find_if(msvcp_lockit::modules,[&](const auto& m){return !m.managed && m.version==ver;});
            const auto& fmt=*std::ranges::find_if(msvcp_num_put_formats::entries,[&](const auto& e){
                return e.operation==msvcp_num_put_formats::Operation::Floating && msvcp_num_put_formats::supports(*module,e,x86_);
            });
            bind_field("float_formatters",row*2,lockit_base,std::string(msvcp_num_put_formats::routine(*module,fmt)));
            if(const auto* owner=crt_output_format::provider(ver==60?"msvcrt.dll":"msvcr"+std::to_string(ver)+".dll"))
                bind_value("float_formatters",row*2+1,crt_output_format::flag_cell(runtime_.builtin_images,x86_,*owner).value);
            for(unsigned k=0;k<(ver==60?2U:3U);++k){
                bind_field("float_fields",row*3+k,field_base,"fput"+std::to_string(ver)+"_"+std::to_string(k));
                bind_field("integer_fields",row*3+k,field_base,"iput"+std::to_string(ver)+"_"+std::to_string(k));
            }
        }
        for(unsigned k=0;k<2;++k){
            bind_field("pointer60_fields",k*2,lockit_base,k?"npout60w_bytes":"npout60d_span");
            bind_field("pointer60_fields",k*2+1,lockit_base,k?"npout60w_repeat":"npout60d_repeat");
        }
        // 雙向文字物件留在客體 heap。分類回呼可直接在相同的執行緒與 ABI 內重入 ICU。
        static constexpr std::array bidi_imports{PrivateImageImport{"icu.dll","u_charType"},
                                                 PrivateImageImport{"msvcrt.dll","abort"}};
        initialize_guest_image(icu_bidi::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_bidi::image_x86}:
            std::span<const std::uint8_t>{icu_bidi::image_x64},u"[guest-icu-bidi]",icu_enumeration::heap_imports,
            bidi_imports,icu_bidi::image_slots);
        initialize_guest_image(icu_charset_detection::image_address(x86_),
            x86_?std::span<const std::uint8_t>{icu_charset_detection::image_x86}:
                 std::span<const std::uint8_t>{icu_charset_detection::image_x64},u"[guest-icu-charset-detection]");
        initialize_guest_image(icu_region::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_region::image_x86}:
            std::span<const std::uint8_t>{icu_region::image_x64},u"[guest-icu-region]");
        initialize_guest_image(icu_idna::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_idna::image_x86}:
            std::span<const std::uint8_t>{icu_idna::image_x64},u"[guest-icu-idna]");
        initialize_guest_image(icu_time_scale::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_time_scale::image_x86}:
            std::span<const std::uint8_t>{icu_time_scale::image_x64},u"[guest-icu-time-scale]");
        initialize_guest_image(icu_numbering_system::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_numbering_system::image_x86}:
            std::span<const std::uint8_t>{icu_numbering_system::image_x64},u"[guest-icu-numbering-system]");
        initialize_guest_image(icu_gender::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_gender::image_x86}:
            std::span<const std::uint8_t>{icu_gender::image_x64},u"[guest-icu-gender]");
        initialize_guest_image(icu_display_names::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_display_names::image_x86}:
            std::span<const std::uint8_t>{icu_display_names::image_x64},u"[guest-icu-display-names]");
        initialize_guest_image(icu_resources::image_address(x86_),x86_?std::span<const std::uint8_t>{icu_resources::image_x86}:
            std::span<const std::uint8_t>{icu_resources::image_x64},u"[guest-icu-resources]");
        static const bool mf_buffer_lowering=[] {const auto* v=std::getenv("X64ARM_GUEST_MF_BUFFER");return !v || std::string_view(v)!="0";}();
        if(mf_buffer_lowering && trace_services_.empty() && !startup_profile::enabled())
            mf_buffer::initialize(memory,runtime_.builtin_images,x86_,callback_return_.value);
        static const bool xaudio_lowering_enabled=[] {const auto* v=std::getenv("X64ARM_GUEST_XAUDIO");return !v || std::string_view(v)!="0";}();
        if(xaudio_lowering_enabled && trace_services_.empty() && !startup_profile::enabled())
            xaudio_lowering::initialize(memory,runtime_.builtin_images,x86_,callback_return_.value);
        static const bool d3d9_formats_lowering=[] {const auto* v=std::getenv("X64ARM_GUEST_D3D9_FORMATS");return !v || std::string_view(v)!="0";}();
        if(d3d9_formats_lowering && trace_services_.empty() && !startup_profile::enabled() && !std::getenv("X64ARM_TRACE_GRAPHICS_ERRORS"))
            d3d9_formats::initialize(memory,runtime_.builtin_images,x86_,callback_return_.value,
                {resolve("crt","sin").value,resolve("crt","cos").value,resolve("crt","acos").value,resolve("msvcrt.dll","rand").value});
        // ConcRT concurrent_queue 基底只有客體實作（宿主僅承接 bad_alloc 拋出），追蹤服務或啟動剖析時同樣映射。
        concrt_resource_ids_rva_=concrt_queue::initialize(memory,runtime_.builtin_images,x86_,callback_return_.value,
            concrt_resource::node_count(runtime_.processor_count),{
            resolve("crt","_aligned_malloc").value,resolve("crt","_aligned_free").value,resolve("kernel32.dll","SwitchToThread").value,
            resolve("concrt140.dll",x86_?concrt_queue::throw_exception_x86:concrt_queue::throw_exception_x64).value,
            resolve("crt","_purecall").value,
            resolve("msvcp140.dll",x86_?"?_Xlength_error@std@@YAXPBD@Z":"?_Xlength_error@std@@YAXPEBD@Z").value,resolve("msvcp140.dll","?_Xbad_alloc@std@@YAXXZ").value,
            resolve("crt","malloc").value,resolve("crt","free").value,
            resolve("concrt140.dll","?GetNumberOfVirtualProcessors@CurrentScheduler@Concurrency@@SAIXZ").value,
            resolve("ntdll.dll","RtlCaptureStackBackTrace").value,
            resolve("kernel32.dll","CreateTimerQueue").value,resolve("kernel32.dll","DeleteTimerQueueEx").value,
            resolve("kernel32.dll","CreateThreadpoolTimer").value,resolve("kernel32.dll","SetThreadpoolTimer").value,
            resolve("kernel32.dll","WaitForThreadpoolTimerCallbacks").value,resolve("kernel32.dll","CloseThreadpoolTimer").value,
            resolve("concrt140.dll",x86_?"?CurrentContext@Context@Concurrency@@SAPAV12@XZ":"?CurrentContext@Context@Concurrency@@SAPEAV12@XZ").value});
        {
            const auto base=callback_return_.value+vcomp_image_offset;
            const auto bytes=x86_?std::span<const std::uint8_t>{vcomp::image_x86}:std::span<const std::uint8_t>{vcomp::image_x64};
            auto parsed=parse_pe_image(bytes,GuestAddress{base},true,memory.limit());
            if(parsed.metadata.image_size>0x10000 || !parsed.delay_imports.empty())
                throw std::logic_error("VCOMP 常駐映像的大小或匯入不符");
            map_pe_image(memory,parsed);
            bind_pe_imports(memory,parsed,[&](const PeImport& item){
                if(item.dll!="KERNEL32.dll" || item.by_ordinal)throw std::logic_error("VCOMP 含有預期外的外部相依");
                return resolve("kernel32.dll",item.symbol);
            });
            auto image=std::move(parsed.runtime);image.private_code=true;image.path=u"[guest-vcomp]";
            for(auto& [name,entry]:image.export_names)entry=image.export_ordinals.at(entry);
            runtime_.builtin_images.emplace(base,std::move(image));
        }
        {
            const auto base=callback_return_.value+d3dx_thread_pump_offset;
            const auto bytes=x86_?std::span<const std::uint8_t>{d3dx_thread_pump::image_x86}:
                std::span<const std::uint8_t>{d3dx_thread_pump::image_x64};
            auto parsed=parse_pe_image(bytes,GuestAddress{base},true,memory.limit());
            if(parsed.metadata.image_size>0x10000 || !parsed.delay_imports.empty())
                throw std::logic_error("D3DX Thread Pump 常駐映像不合法");
            map_pe_image(memory,parsed);
            bind_pe_imports(memory,parsed,[&](const PeImport& item){
                if(!item.by_ordinal){
                    if(item.dll=="KERNEL32.dll")return resolve("kernel32.dll",item.symbol);
                    if((item.dll=="d3dx9_43.dll" || item.dll=="D3DX9_43.dll") && item.symbol=="D3DXCreateBuffer")
                        return resolve("d3dx9_43.dll",item.symbol);
                    if(item.dll=="D3DCOMPILER_47.dll" && (item.symbol=="D3DCompile" || item.symbol=="D3DPreprocess" ||
                        item.symbol=="D3DCreateBlob"))
                        return resolve("d3dcompiler_47.dll",item.symbol);
                    if(item.dll=="d3d10.dll" && (item.symbol=="D3D10CreateEffectFromMemory" ||
                        item.symbol=="D3D10CreateEffectPoolFromMemory"))
                        return resolve("d3d10.dll",item.symbol);
                }
                throw std::logic_error("D3DX 常駐映像含有預期外的外部相依");
            });
            auto image=std::move(parsed.runtime);
            image.private_code=true;
            image.path=u"[guest-d3dx-thread-pump]";
            for(auto& [name,entry]:image.export_names)entry=image.export_ordinals.at(entry);
            runtime_.builtin_images.emplace(base,std::move(image));
        }
        // 常駐執行器直接接續已驗證目標，省去完整服務邊界；明確 0／1 仍可覆寫。
        // 傳統平行批次曾因頻繁喚醒增加成本，呼叫端未選定常駐執行器時維持原預設。
        // 在載入初始化時完成配置，不在執行中改寫已被轉譯器當成常數的 CFG cell。
        static const int guard_setting=[] {const auto* setting=std::getenv("X64ARM_CFG_FAST_PATH");return setting?(std::string_view(setting)=="1"?1:0):-1;}();
        const bool guard_fast_path=guard_setting>=0?guard_setting==1:resident_translation;
        if(trace_services_.empty() && guard_fast_path){
            // CFG 檢查／dispatch 的客體快速路徑：以已驗證目標表避免每次間接呼叫都離開 JIT 進入服務分派。
            // 未命中仍跳到原服務 stub 做完整檢查並填表；映射撤銷或權限變更後整表清空（refresh_guard_table）。
            std::vector<std::uint8_t> code(GuestMemory::guest_page_size,0xcc);
            if(x86_)std::copy(guard_fast_code_x86.begin(),guard_fast_code_x86.end(),code.begin());
            else if(guard_two_way())std::copy(guard_fast_code_two_way.begin(),guard_fast_code_two_way.end(),code.begin());
            else std::copy(guard_fast_code.begin(),guard_fast_code.end(),code.begin());
            guard_fast_code_=GuestAddress{callback_return_.value+guard_code_page_offset};
            guard_fast_table_=GuestAddress{callback_return_.value+guard_table_page_offset};
            const auto patch=[&](std::size_t at,std::uint64_t value,unsigned width=8){for(unsigned n=0;n<width;++n)code[at+n]=static_cast<std::uint8_t>(value>>(8*n));};
            if(x86_){
                for(const auto& [at,offset]:std::array<std::pair<unsigned,unsigned>,4>{{{0x17,0},{0x20,4},{0x2c,8},{0x35,12}}})
                    patch(at,guard_fast_table_.value+offset,4);
                patch(0x45,guard_fast_code_.value+guard_slow_check_cell,4);
                if(!guard_two_way()){
                    patch(0x10,guard_table_entries-1,4);
                    // 單路模式在第一槽不符時直接走 slow，不讀表尾之外的第二槽。
                    code[0x1c]=0x40-0x1d;code[0x26]=0x40-0x27;
                }
            }else{
                patch(guard_check_table_slot,guard_fast_table_.value);patch(guard_dispatch_table_slot,guard_fast_table_.value);
            }
            patch(guard_slow_check_cell,callback_return_.value+0x60);patch(guard_slow_dispatch_cell,callback_return_.value+0x70);
            memory.map(guard_fast_code_,GuestMemory::guest_page_size,read_execute,code);
            // 空項為全 1（非正規位址），不會與任何合法目標相等。
            memory.map(guard_fast_table_,guard_table_bytes,read_write,std::vector<std::uint8_t>(guard_table_bytes,0xff));
            guard_table_generation_=guard_table_key(memory);
        }}
    auto files = [&]{startup_profile::Scope filesystem("services","filesystem",true);
        return ReadOnlyFiles(filesystem_root, c_drive, writable_files, install_root, drives);}();
    files.set_certificate_roots_file(certificate_roots_file);
    files.set_dos_path_normalization(true);
    // Windows 的相對路徑必須由明確的客體工作目錄解析，不能擴張 backend 的相對根目錄能力。
    if(filesystem_root.empty() && !c_drive.empty()){
        const auto error=files.set_current_directory("C:/");
        if(error)throw std::runtime_error("無法設定 Windows 初始工作目錄，錯誤 "+std::to_string(error));
    }
    const auto ensure_directory=[](ReadOnlyFiles& target,std::string_view directory){
        const auto path="C:/"+std::string(directory);const auto info=target.information(path);
        if(!info.error){if(!(info.metadata.attributes&16))throw std::runtime_error("Windows 系統路徑不是目錄："+path);return;}
        if(info.error==5)return;
        if(info.error!=2 && info.error!=3)throw std::runtime_error("無法查詢 Windows 系統目錄："+path+"，錯誤 "+std::to_string(info.error));
        const auto error=target.create_directory(path);
        if(error && error!=183 && error!=5)throw std::runtime_error("無法建立 Windows 系統目錄："+path+"，錯誤 "+std::to_string(error));
    };
    // 共用安裝目錄保留原本的系統初始化權限，不能套用一般使用者的
    // default DACL，否則 LocalSystem 服務會失去存取新 Sandbox 的權限。
    if(writable_files && !c_drive.empty()){
        startup_profile::Scope directories("services","system_directories",true);
        security::NativeFileIdentityScope identities;
        for(const auto directory:{"Program Files","Program Files/Common Files","Program Files (x86)","Program Files (x86)/Common Files","Windows","Windows/Fonts"})ensure_directory(files,directory);
    }
    const auto bytes = utf16_bytes(command_line);
    memory.map(command_line_address_, (bytes.size()+4095)&~std::size_t{4095}, read_write, bytes);
    filesystem_ = std::move(files);
    // C:\\Windows\\Fonts：以唯讀備援提供宿主 macOS 的補充字型（Arial、Tahoma、Verdana、Times New Roman 等 TrueType 檔），
    // 給自行讀取字型檔的程式（Java AWT、FreeType、遊戲 UI 字型載入）使用；GDI 仍走原生字型。沒有宿主 C 槽或目錄時略過。
    // 目錄本身仍是 C 槽的 Windows\\Fonts：安裝程式複製字型會寫入 C 槽，同名時 C 槽優先；找不到才讀宿主字型。
    // X64ARM 子目錄的共用字型掛載較長，依最長前綴仍優先。X64ARM_HOST_FONTS=0 可關閉以便對照。
    if(!c_drive.empty()){
        static const bool host_fonts=[] {const auto* value=std::getenv("X64ARM_HOST_FONTS");return !value || std::string_view(value)!="0";}();
        std::error_code error;const std::filesystem::path supplemental{"/System/Library/Fonts/Supplemental"};
        if(host_fonts && std::filesystem::is_directory(supplemental,error))try{filesystem_.mount_fallback("C:/Windows/Fonts",supplemental);}catch(const std::exception&){}
    }
    initialize_runtime(memory, command_line);
    // CRT 的資料匯出已初始化，才將實際 id 儲存格位址填入唯讀的 facet 映像。
    const auto dispatch_base=msvcp_numeric_dispatch::image_address(x86_);
    if(const auto image=runtime_.builtin_images.find(dispatch_base);image!=runtime_.builtin_images.end()){
        auto at=dispatch_base+image->second.export_names.at("guest_ctype_id_cells");
        const unsigned width=x86_?4:8;
        for(const unsigned version:{100U,110U,120U,140U})for(unsigned kind=0;kind<3;++kind){
            const auto id=msvcp_ctype_id(version,kind);
            if(!id.value)throw std::logic_error("找不到 ctype 的 locale::id");
            const auto data=std::bit_cast<std::array<std::uint8_t,8>>(id.value);
            memory.initialize_readonly(GuestAddress{at},std::span(data).first(width));
            at+=width;
        }
        namespace insert=msvcp_stream_insert;
        const auto text_base=msvcp90_string::image_address(x86_);
        const auto& text_exports=runtime_.builtin_images.at(text_base).export_names;
        const auto bind_insert=[&](std::string_view table,unsigned index,std::uint64_t target){
            const auto data=std::bit_cast<std::array<std::uint8_t,8>>(target);
            memory.initialize_readonly(GuestAddress{text_base+text_exports.at(std::string(table))+index*width},std::span(data).first(width));
        };
        for(unsigned row=0;row<insert::rows;++row)for(unsigned kind=0;kind<insert::kinds;++kind){
            const auto fields=msvcp_insert_facets(insert::versions[row],kind);
            if(!fields[0] || !fields[1] || !fields[2] || !fields[3] || !fields[4] || !fields[6])throw std::logic_error("缺少數值輸出的內建 facet");
            for(unsigned i=0;i<insert::facet_fields;++i)bind_insert(insert::facets_table,(row*insert::kinds+kind)*insert::facet_fields+i,fields[i]);
        }
        for(const auto& e:insert::entries())if(e.win32==x86_){
            const auto slow=host_service_stub(e.dll,e.name);
            if(!slow.value)throw std::logic_error("缺少數值輸出的宿主服務："+e.name);
            bind_insert(insert::hosts_table,(e.row*insert::kinds+e.kind)*insert::operations+e.operation,slow.value);
        }
        for(unsigned row=0;row<insert::rows;++row)
            bind_insert(insert::lookup_hosts,row,host_service_stub(msvcp_string_stream::lookup,"msvcp"+std::to_string(insert::versions[row])+".dll").value);
        bind_insert(insert::text_host,0,host_service_stub("x64arm.msvc",insert::text_service).value);
        const auto category_hosts=dispatch_base+image->second.export_names.at("time_category_hosts");
        const auto format_hosts=dispatch_base+image->second.export_names.at("time_format_hosts");
        constexpr auto family_count=std::size(msvcp_time_lifetime::families);
        for(unsigned row=0;row<family_count;++row){
            const auto dll=msvcp_time_lifetime::families[row];
            const unsigned ver=msvcp_detail::stream_version(dll);
            if(row && ver<=90){
                const auto start=dispatch_base+image->second.export_names.at("punct_category_hosts");
                for(const auto& entry:msvcp_numpunct::lifetime){
                    if(entry.op!=msvcp_numpunct::Op::Category || !msvcp_numpunct::supports(entry,ver,x86_))continue;
                    const auto host=host_service_stub(dll,x86_?entry.x86:entry.x64);
                    if(!host.value)throw std::logic_error("找不到數值標點 facet 的配置服務");
                    const auto data=std::bit_cast<std::array<std::uint8_t,8>>(host.value);
                    memory.initialize_readonly(GuestAddress{start+(row*3+entry.kind)*width},std::span(data).first(width));
                }
            }
            for(const auto& entry:msvcp_time_lifetime::entries){
                const bool format=entry.op==msvcp_time_lifetime::Op::Format;
                if(!format && (entry.op!=msvcp_time_lifetime::Op::Category || !row))continue;
                if(!msvcp_time_lifetime::supports(entry,ver,x86_))continue;
                const auto symbol=entry.symbol(x86_);
                const auto forwarders=detail::builtin_forwarders(dll);
                if(std::ranges::any_of(forwarders,[&](const auto& f){return !f.destination(symbol,x86_).empty();}))continue;
                const auto host=host_service_stub(dll,symbol);
                if(!host.value)throw std::logic_error("找不到時間 facet 的配置服務");
                const auto data=std::bit_cast<std::array<std::uint8_t,8>>(host.value);
                const auto start=format?format_hosts:category_hosts+(msvcp_time_lifetime::output(symbol)?family_count*3*width:0);
                memory.initialize_readonly(GuestAddress{start+(row*3+entry.kind)*width},std::span(data).first(width));
            }
        }
    }
    initialize_msvc_exception_types(memory); initialized_ = true;
    {startup_profile::Scope security("services","security_context",true);refresh_file_security_context();}
    if(writable_files && !c_drive.empty()){
        startup_profile::Scope directories("services","profile_directories",true);
        // 同一批初始化重用成功的 SID／UUID 轉換；每次檔案授權仍讀取當前 ACL。
        // 離開本批次即清除，不把身分或權限結果跨客體呼叫保存。
        security::NativeFileIdentityScope identities;
        // 先載入客體權杖，再查詢與建立標準目錄；不能以尚未初始化的
        // 宿主身分判斷已存在的 Windows DACL。保留使用者明確限制的路徑。
        for(const auto directory:{"Users","Users/User"})ensure_directory(filesystem_,directory);
        const auto& token=runtime_.token_objects.at(1);
        initialize_windows_profile_security(filesystem_,"C:/Users/User",token.user.sid,token.primary_group);
        // 新子目錄必須從已初始化的 profile 繼承使用者權限。
        for(const auto directory:{"Users/User/AppData","Users/User/AppData/Local","Users/User/AppData/Local/Temp","Users/User/AppData/LocalLow","Users/User/AppData/Roaming","Users/User/Desktop","Users/User/Documents","Users/User/Downloads","Users/User/Saved Games"})ensure_directory(filesystem_,directory);
    }
    runtime_.process_creation_time=runtime_.filetime_base;
    map_shared_user_data(memory);
    // 診斷（X64ARM_DIAG_SEAL_PRIVATE_HEADERS=1，預設關閉）：私有常駐映像不在客體記憶體露出 MZ／PE 標頭；
    // 程式碼與資料頁不變，宿主仍以解析後的映像紀錄提供匯出與展開資訊。
    if(std::getenv("X64ARM_DIAG_SEAL_PRIVATE_HEADERS")){
        std::size_t sealed=0;
        for(const auto& [base,image]:runtime_.builtin_images){
            if(!image.private_code)continue;
            try{
                if(memory.load(GuestAddress{base},16)!=0x5a4dU)continue;
                const auto nt=memory.load(GuestAddress{base+0x3c},32);if(nt>=image.size)continue;
                const auto headers=memory.load(GuestAddress{base+nt+24+60},32);
                const auto size=(headers+GuestMemory::guest_page_size-1)&~std::uint64_t{GuestMemory::guest_page_size-1};
                const auto mapped=memory.query(GuestAddress{base});
                if(!size || size>image.size || !mapped || (mapped->permissions&permission(Access::Execute)) || mapped->base.value+mapped->size<base+size)continue;
                memory.initialize_readonly(GuestAddress{base},std::vector<std::uint8_t>(size));++sealed;
            }catch(const MemoryFault&){}
        }
        std::fprintf(stderr,"[seal_private_headers] sealed=%zu\n",sealed);
    }
    retired(memory, 0);
}
std::u16string WindowsServices::map_executable(const std::filesystem::path& path) {
    return utf8_to_utf16(filesystem_.map_executable(path));
}
// x86 VC8 的額外入口需要先轉換暫存器 ABI，再進入同版 CRT 配置路徑。
static constexpr std::pair<std::string_view,const char*> vc8_heap_fastcalls[]{
    {"@_malloc_crt@4","vc8FastMalloc"},
    {"@_calloc_crt@8","vc8FastCalloc"},
    {"@_realloc_crt@8","vc8FastRealloc"}
};
GuestAddress WindowsServices::resolve(std::string_view dll, std::string_view symbol) const {
    return resolve_service(dll,symbol,true);
}
// 匯出列舉的未命中屬正常查詢；共用解析規則，但不配置例外或展開堆疊。
WindowsServices::GuestScratch::~GuestScratch(){for(const auto address:blocks_)(void)services_.free_heap(memory_,address,state_);}
std::uint64_t WindowsServices::GuestScratch::allocate(std::size_t size){
    size=std::max<std::size_t>(size,16);const auto address=services_.allocate_heap(memory_,size);if(!address)return 0;
    try{memory_.write(GuestAddress{address},std::vector<std::uint8_t>(size));blocks_.push_back(address);}
    catch(...){(void)services_.free_heap(memory_,address,state_);throw;}
    return address;
}
std::uint64_t WindowsServices::GuestScratch::text(std::u16string_view value){
    const auto bytes=utf16_bytes(value);const auto address=allocate(bytes.size());if(address)memory_.write(GuestAddress{address},bytes);return address;
}
GuestAddress WindowsServices::host_service_stub(std::string_view family,std::string_view symbol) const {
    // 與客體常式慢路徑槽相同的版面：核心服務之後依 runtime_service_descriptors() 的順序各占 16 bytes，首筆優先。
    if(!stub_base_.value)return GuestAddress{};
    const auto& catalog=runtime_catalog();
    const auto found=catalog.find(family,symbol);
    if(found==catalog.table.size())return GuestAddress{};
    return GuestAddress{stub_base_.value+(services.size()+found)*16};
}
GuestAddress WindowsServices::resolve_service(std::string_view dll,std::string_view symbol,bool required,bool allow_resident) const {
    std::string lower(dll);
    for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if(const auto host=detail::builtin_module_redirect(lower);host!=lower)lower=host;
    if(windows_api_set_name(lower)){
        const auto host=windows_api_set_host(lower);
        if(host==lower){
            if(required)throw std::invalid_argument("API Set 沒有可用的宿主："+lower);
            return GuestAddress{};
        }
        lower=host;
    }
    if(symbol=="_Once" && msvcp_sync::legacy_once_provider(lower)){
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=msvcp_lockit::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at("guest_legacy_once")};
        }
        return host_service_stub(lower,symbol);
    }
    if(const auto routine=msvcp_stream_lifetime::reference_routine(lower,symbol);!routine.empty() && allow_resident){
        const auto base=msvcp90_string::image_address(x86_);
        if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end() && image->second.export_names.contains("typed_ios140_0_init"))
            return GuestAddress{base+image->second.export_names.at(std::string(routine))};
    }
    if(x86_ && lower=="ntoskrnl.exe" && symbol.ends_with("ULONG64") &&
       (symbol.starts_with("READ_REGISTER_") || symbol.starts_with("WRITE_REGISTER_"))){
        if(required)throw std::invalid_argument("64 位元暫存器 API 僅適用於 Win64");
        return GuestAddress{};
    }
    if(crt_port_io::matches(symbol) && (!x86_ || (!crt_locale_exports::provider(lower) && lower!="msvcrt40.dll"))){
        if(required)throw std::invalid_argument("此 CRT 連接埠 I/O 入口只存在於對應的 Win32 模組");
        return GuestAddress{};
    }
    if(!x86_ && lower=="msvcp140_2.dll" && symbol.starts_with("___std_smf_")){
        if(required)throw std::invalid_argument("此特殊數學函式名稱僅適用 x86 stdcall");
        return GuestAddress{};
    }
    if(!x86_ && symbol=="__p__fileinfo" && std::ranges::find(crt_file_modes::legacy,lower)!=std::end(crt_file_modes::legacy)){
        if(required)throw std::invalid_argument("舊版 CRT 的 fileinfo 入口僅適用 Win32");
        return GuestAddress{};
    }
    if((symbol=="__pioinfo" || symbol=="__badioinfo") && !runtime_.modules.contains(lower)){
        for(const auto& field:crt_lowio_exports::exports(lower,x86_))if(field.name==symbol){
            const auto initial=symbol=="__badioinfo"?runtime_.bad_ioinfo:
                crt_locale_exports::provider(lower)->version>=80?runtime_.versioned_lowio_table:runtime_.lowio_table;
            if(initial)return GuestAddress{initial};
        }
    }
    if(symbol=="_pctype" || symbol=="_pwctype"){
        const auto* owner=crt_token::provider(lower);
        if(owner && crt_ctype_tables::owns(*owner) && !runtime_.modules.contains(lower)){
            // 直接服務呼叫也可早於 PE 具現化；初始格與查詢函式使用相同的程序狀態。
            return GuestAddress{runtime_base_.value+crt_ctype_boot_cell(owner->slot,symbol=="_pwctype")};
        }
    }
    if(symbol=="rand_s"){
        const auto* owner=crt_token::provider(lower);
        if(owner && owner->version==crt_token::Version::Legacy){
            if(required)throw std::invalid_argument("此版本的 CRT 未匯出 rand_s");
            return GuestAddress{};
        }
    }
    if(symbol.find("tok")!=std::string_view::npos){
        const auto* owner=crt_token::provider(lower);
        const auto* token=crt_token::entry(symbol);
        if(owner && token && !crt_token::supports(owner->version,*token)){
            if(!required)return GuestAddress{};
            throw std::invalid_argument("此 CRT 未匯出該分詞入口："+lower+"!"+std::string(symbol));
        }
    }
    if(msvcp_iostream::family(symbol) || msvcp_iostream::bound_member_family(symbol)){
        const auto forward=msvcp_iostream::forwarded_provider(lower);
        const auto provider=forward.empty()?std::string_view(lower):forward;
        const auto* member=msvcp_iostream::bound_member(provider,symbol,x86_);
        const auto* e=member?member->type:msvcp_iostream::find(provider,symbol,x86_);
        if(e){
            if(symbol==e->table)return builtin_constant_address(provider,symbol);
            const auto base=msvcp_iostream::image_address(x86_);
            const auto image=runtime_.builtin_images.find(base);
            static const bool enabled=[] {const auto* v=std::getenv("X64ARM_GUEST_CPP_STREAMS");return !v || std::string_view(v)!="0";}();
            if(allow_resident && enabled && trace_services_.empty() && !startup_profile::enabled() && image!=runtime_.builtin_images.end()){
                const auto op=symbol.starts_with("??1")?msvcp_iostream::Destruction::Base:msvcp_iostream::Destruction::Complete;
                return GuestAddress{base+image->second.export_names.at(member?member->routine:e->routine(op))};
            }
            return host_service_stub(provider,symbol);
        }
        if(msvcp_iostream::bound_member(provider,symbol,!x86_) || msvcp_iostream::find(provider,symbol,!x86_)){
            if(required)throw std::invalid_argument("串流成員的客體架構不符");
            return GuestAddress{};
        }
    }
    if(msvcp_fstream::family(symbol) && msvcp_detail::legacy_version(lower)){
        if(symbol.starts_with("??_7")){
            if(const auto address=builtin_constant_address(lower,symbol);address.value)return address;
        }
        if(const auto* e=msvcp_fstream::find(lower,symbol,x86_)){
            if(msvcp_fstream::resident(*e) && allow_resident && trace_services_.empty() && !startup_profile::enabled()){
                static const bool enabled=[] {const auto* v=std::getenv("X64ARM_GUEST_CPP_STREAMS");return !v || std::string_view(v)!="0";}();
                const auto base=msvcp_filebuf::stream_image_address(x86_);
                if(const auto image=runtime_.builtin_images.find(base);enabled && image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at(msvcp_fstream::routine(*e))};
            }
            return host_service_stub(lower,symbol);
        }
    }
    if(symbol.starts_with("??_7?$basic_filebuf@")){
        if(const auto address=builtin_constant_address(lower,symbol);address.value)return address;
    }
    if(msvcp_detail::legacy_version(lower) && (msvcp_filebuf::attachment_family(symbol) || msvcp_filebuf::lifetime_family(symbol))){
        const auto* entry=msvcp_filebuf::attachment(lower,symbol,x86_);
        const auto* life=msvcp_filebuf::lifetime(lower,symbol,x86_);
        if(entry || life){
            static const bool enabled=[] {const auto* v=std::getenv("X64ARM_GUEST_CPP_STREAMS");return !v || std::string_view(v)!="0";}();
            const auto base=life || entry->stream?msvcp_filebuf::stream_image_address(x86_):msvcp_classic::image_address(x86_);
            if(allow_resident && enabled && trace_services_.empty() && !startup_profile::enabled())
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at(life?life->routine:entry->routine)};
            return host_service_stub(lower,symbol);
        }
        if(required)throw std::invalid_argument("檔案串流入口與 CRT 或客體架構不符");
        return GuestAddress{};
    }
    if(msvcp_detail::legacy_version(lower) && (msvcp_filebuf::transfer_family(symbol) || msvcp_filebuf::buffering_family(symbol))){
        const auto* transfer=msvcp_filebuf::transfer(lower,symbol,x86_);
        if(const auto* e=transfer?transfer:msvcp_filebuf::buffering(lower,symbol,x86_)){
            static const bool enabled=[] {const auto* v=std::getenv("X64ARM_GUEST_CPP_STREAMS");return !v || std::string_view(v)!="0";}();
            if(allow_resident && enabled && trace_services_.empty() && !startup_profile::enabled()){
                const auto base=msvcp_classic::image_address(x86_);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
                    const auto routine=transfer?msvcp_filebuf::transfer_routine(*e,symbol):(symbol==e->setbuf?"file_set":"file_sync")+std::to_string(e->version)+"_"+std::to_string(e->kind);
                    return GuestAddress{base+image->second.export_names.at(routine)};
                }
            }
            return host_service_stub(lower,symbol);
        }
        if(required)throw std::invalid_argument("檔案緩衝區入口與 CRT 或客體架構不符");
        return GuestAddress{};
    }
    if(msvcp_detail::legacy_version(lower) && (msvcp_filebuf::access_family(symbol) || symbol.starts_with("?_Init@?$basic_filebuf@"))){
        const auto* query=msvcp_filebuf::access(lower,symbol,x86_);
        const auto* init=msvcp_filebuf::initializer(lower,symbol,x86_);
        if(query || init){
            const auto& routine=query?query->routine:init->routine;
            if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
                const auto image=runtime_.builtin_images.find(msvcp90_string::image_address(x86_));
                if(image!=runtime_.builtin_images.end())if(const auto it=image->second.export_names.find(routine);it!=image->second.export_names.end())
                    return GuestAddress{image->first+it->second};
            }
            return host_service_stub(lower,symbol);
        }
        if(required)throw std::invalid_argument("檔案串流查詢入口與 CRT 或客體架構不符");
        return GuestAddress{};
    }
    if(msvcp_detail::legacy_version(lower) && msvcp_stringbuf::family(symbol)){
        if(const auto* e=msvcp_stringbuf::find(lower,symbol,x86_)){
            if(allow_resident && !e->native.empty()){
                const auto image=runtime_.builtin_images.find(msvcp90_string::image_address(x86_));
                if(image!=runtime_.builtin_images.end())if(const auto native=image->second.export_names.find(e->native);native!=image->second.export_names.end())
                    return GuestAddress{image->first+native->second};
            }
            return host_service_stub(lower,symbol);
        }
        if(required)throw std::invalid_argument("字串緩衝區入口與模組或客體架構不符");
        return GuestAddress{};
    }
    if((symbol==msvcp_standard_outputs::sync_exchange || symbol==msvcp_standard_outputs::sync_getter(x86_)
        || symbol==msvcp_standard_outputs::sync_getter(!x86_)) && std::ranges::find(msvcp_standard_outputs::modules,lower)!=msvcp_standard_outputs::modules.end()){
        if(!msvcp_standard_outputs::streams(lower,x86_).empty()){
            if(symbol==msvcp_standard_outputs::sync_exchange){
                static const bool enabled=[] {const auto* flag=std::getenv("X64ARM_GUEST_CPP_STREAMS");return !flag || std::string_view(flag)!="0";}();
                const auto base=msvcp_lockit::image_address(x86_);
                if(allow_resident && enabled && trace_services_.empty() && !startup_profile::enabled()){
                    if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                        return GuestAddress{base+image->second.export_names.at(std::string(lower))};
                }
                return host_service_stub(lower,symbol);
            }
            if(msvcp_standard_outputs::has_getters(lower) && symbol==msvcp_standard_outputs::sync_getter(x86_))
                return host_service_stub(lower,symbol);
        }
        if(required)throw std::invalid_argument("串流同步入口與 CRT 或客體架構不符");
        return GuestAddress{};
    }
    if(msvcp_standard_outputs::getter(lower,symbol,x86_))return host_service_stub(lower,symbol);
    if(msvcp_standard_outputs::getter(lower,symbol,!x86_)){
        if(required)throw std::invalid_argument("標準串流參考入口的 ABI 與客體架構不符");
        return GuestAddress{};
    }
    if(const auto ver=msvcp_detail::stream_version(lower);msvcp_standard_init::provider(ver) && msvcp_standard_init::family(ver,symbol)){
        if(const auto* e=msvcp_standard_init::find(ver,symbol,x86_)){
            static const bool enabled=[] {const auto* flag=std::getenv("X64ARM_GUEST_CPP_STREAMS");return !flag || std::string_view(flag)!="0";}();
            if(!e->routine.empty() && allow_resident && enabled && trace_services_.empty() && !startup_profile::enabled()){
                const auto base=msvcp_iostream::image_address(x86_);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    if(const auto routine=image->second.export_names.find(e->routine);routine!=image->second.export_names.end())
                        return GuestAddress{base+routine->second};
            }
            return host_service_stub(lower,symbol);
        }
        if(required)throw std::invalid_argument("標準串流初始化入口與 CRT 或架構不符");
        return GuestAddress{};
    }
    if(const auto* word_provider=msvcp_lockit::module(lower);word_provider && !word_provider->managed && lower!="msvcp120_app.dll" && lower!="msvcp_win.dll" && (msvcp_ios_words::family(symbol) || msvcp_ios_base::family(symbol) || msvcp_basic_ios::family(symbol) || msvcp_ios_locale::family(symbol))){
        const auto* word=msvcp_ios_words::find(word_provider->version,symbol,x86_);
        const auto* lifetime=msvcp_ios_base::find(lower,symbol,x86_);
        const auto* typed=msvcp_basic_ios::find(lower,symbol,x86_);
        const auto* locale=msvcp_ios_locale::find(lower,symbol,x86_);
        if(word || lifetime || typed || locale){
            const auto& routine=word?word->routine:lifetime?lifetime->routine:typed?typed->routine:locale->routine;
            static const bool enabled=[] {const auto* value=std::getenv("X64ARM_GUEST_CPP_STREAMS");return !value || std::string_view(value)!="0";}();
            if(allow_resident && enabled && trace_services_.empty() && !startup_profile::enabled()){
                const auto base=msvcp90_string::image_address(x86_);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
                    if(const auto it=image->second.export_names.find(routine);it!=image->second.export_names.end())return GuestAddress{base+it->second};
                }
            }
            return host_service_stub(lower,symbol);
        }
        if(required)throw std::invalid_argument("此 CRT 或架構未提供該串流延伸欄位入口");
        return GuestAddress{};
    }
    if(msvcp_stream_position::family(symbol)){
        if(msvcp_stream_position::find(lower,symbol,x86_))return host_service_stub(lower,symbol);
        if(const auto* provider=msvcp_lockit::module(lower);provider && !provider->managed && lower!="msvcp120_app.dll" && lower!="msvcp_win.dll"){
            if(required)throw std::invalid_argument("串流定位入口與模組或客體架構不符");
            return GuestAddress{};
        }
    }
    if(msvcp_istream_get::family(symbol)){
        if(msvcp_istream_get::find(lower,symbol,x86_))return host_service_stub(lower,symbol);
        if(msvcp_istream_get::find(lower,symbol,!x86_)){
            if(required)throw std::invalid_argument("輸入串流成員的客體架構不符");
            return GuestAddress{};
        }
    }
    if(const auto* e=msvcp_stream_insert::find(lower,symbol,x86_)){
        static const bool enabled=[] {const auto* v=std::getenv("X64ARM_GUEST_CPP_STREAMS");return !v || std::string_view(v)!="0";}();
        if(allow_resident && enabled && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=msvcp90_string::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(e->routine)};
        }
        return host_service_stub(lower,symbol);
    }
    if(msvcp_stream_number::find(lower,symbol,x86_))return host_service_stub(lower,symbol);
    if(msvcp_stream_number::find(lower,symbol,!x86_)){
        if(required)throw std::invalid_argument("數值串流入口的客體架構不符");
        return GuestAddress{};
    }
    if(msvcp_istream_manip::find(lower,symbol,!x86_)){
        if(required)throw std::invalid_argument("串流操控入口的客體架構不符");
        return GuestAddress{};
    }
    if(const auto* e=msvcp_istream_manip::find(lower,symbol,x86_)){
        static const bool enabled=[] {const auto* v=std::getenv("X64ARM_GUEST_CPP_STREAMS");return !v || std::string_view(v)!="0";}();
        if((e->output_function() || !e->resident.empty()) && allow_resident && enabled && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=msvcp90_string::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(e->resident.empty()?e->body:e->resident)};
        }
        return host_service_stub(lower,symbol);
    }
    if(lower.starts_with("msvcp") && msvcp_string_stream::family(symbol)){
        if(msvcp_string_stream::find(lower,symbol,x86_))return host_service_stub(lower,symbol);
        if(!required)return GuestAddress{};
        throw std::invalid_argument("此 CRT 或架構未提供該字串串流入口");
    }
    const auto* string_query=msvcp90_string::query_provider(lower)?msvcp90_string::query_binding(symbol):nullptr;
    if(msvcp_streamsize_manip::matches(symbol)){
        const auto* module=msvcp_lockit::module(lower);
        if(module && module->managed)
            return resolve_service(module->version==80?"msvcp80.dll":"msvcp90.dll",symbol,required,allow_resident);
    }
    // VC6～10 的 facet 參考計數都是虛擬表後的 size_t，這兩個非虛擬成員共用 ABI。
    const unsigned stream_version=msvcp_detail::stream_version(lower);
    if(const auto routine=msvcp_legacy_mb::routine(lower,symbol,true);!routine.empty()){
        if(!x86_ && (stream_version==70 || stream_version==71)){
            if(required)throw std::invalid_argument("此版 STL 的多位元組入口僅支援 x86");
            return GuestAddress{};
        }
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=msvcp_collate::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(routine)};
        }
    }
    if(stream_version>=80 && allow_resident && trace_services_.empty() && !startup_profile::enabled() &&
       lower!="msvcp120_app.dll" && lower!="msvcp_win.dll"){
        if(symbol=="_Getwctype" || symbol=="_Getwctypes" || symbol=="_Tolower" || symbol=="_Toupper" ||
           symbol=="_Towlower" || symbol=="_Towupper"){
            const auto base=msvcp_lockit::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
                const auto key=std::string(stream_version<=100?"old":"modern")+std::string(symbol);
                return GuestAddress{base+image->second.export_names.at(key)};
            }
        }
    }
    if((symbol=="_Mbrtowc" || symbol=="_Wcrtomb" || symbol=="__Wcrtomb_lk") &&
       (lower=="msvcp80.dll" || lower=="msvcp90.dll" || lower=="msvcp100.dll" ||
        lower=="msvcp110.dll" || lower=="msvcp120.dll" || lower=="msvcp140.dll") &&
       allow_resident && trace_services_.empty() && !startup_profile::enabled()){
        const auto base=msvcp_collate::image_address(x86_);
        if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
            const unsigned layout=stream_version<=100?0:stream_version<140?1:2;
            constexpr const char* routines[][2]={{"coll_decode_lcid","coll_encode_lcid"},
                {"coll_decode_compact","coll_encode_compact"},{"coll_decode_wide","coll_encode_wide"}};
            return GuestAddress{base+image->second.export_names.at(routines[layout][symbol!="_Mbrtowc"])};
        }
    }
    if(msvcp_launch::owner(lower)){
        if(symbol==msvcp_launch::table)return builtin_constant_address(lower,symbol);
        if(const auto* e=msvcp_launch::find(symbol)){
            if(symbol!=(x86_?e->x86:e->x64)){
                if(required)throw std::invalid_argument("此架構未匯出該 _Pad 成員");
                return GuestAddress{};
            }
            const auto base=msvcp_numeric_lifetime::money_image_address(x86_);
            const auto image=runtime_.builtin_images.find(base);
            if(allow_resident && trace_services_.empty() && !startup_profile::enabled() && image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(msvcp_launch::target(lower,*e))};
            return host_service_stub(lower,symbol);
        }
    }
    if(const auto* entry=msvcp_sto::find(symbol);entry && !legacy_decimal::provider(lower)){
        const auto* module=msvcp_lockit::module(lower);
        if(!module || msvcp_sto::spelling(*module,*entry,x86_)!=symbol){
            if(required)throw std::invalid_argument("此版本或架構未提供該浮點轉換入口");
            return GuestAddress{};
        }
        const auto base=msvcp_float::image_address(x86_);
        const auto image=runtime_.builtin_images.find(base);
        if(image!=runtime_.builtin_images.end() && allow_resident && trace_services_.empty() && !startup_profile::enabled())
            return GuestAddress{base+image->second.export_names.at(msvcp_sto::routine(lower,*entry))};
        return host_service_stub(lower,symbol);
    }
    if(const auto* entry=msvcp_float::find(symbol)){
        const auto* module=msvcp_lockit::module(lower);
        if(!module || !msvcp_float::provides(*module,entry->op) || entry->name(module->managed,x86_)!=symbol ||
           !detail::builtin_arch_supported(lower,x86_)){
            if(required)throw std::invalid_argument("此版本或架構未提供該浮點運算入口");
            return GuestAddress{};
        }
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            if(entry->op==msvcp_float::Operation::Classify)return resolve_service("crt",std::string(entry->target),required,allow_resident);
            const auto base=entry->op==msvcp_float::Operation::Polynomial?msvcp_numeric_lifetime::money_image_address(x86_):msvcp_float::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(std::string(entry->target))};
        }
        return host_service_stub(lower,symbol);
    }
    if(symbol.starts_with("?_Random_device@")){
        for(const auto& provider:msvcp_mp_integer::providers)
            if(provider.dll==lower && provider.random_device()==symbol)return host_service_stub(lower,symbol);
        if(required)throw std::invalid_argument("此版本未提供該亂數裝置入口");
        return GuestAddress{};
    }
    if(symbol.starts_with("?_XLgamma@")){
        const auto binding=msvcp_mp_integer::gamma_binding(lower,symbol);
        if(binding.routine.empty()){
            if(required)throw std::invalid_argument("此版本未提供該 Gamma 入口");
            return GuestAddress{};
        }
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            if(!binding.legacy)return resolve_service("crt",std::string(binding.routine),required,allow_resident);
            const auto base=msvcp_numeric_lifetime::money_image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(std::string(binding.routine))};
        }
        return host_service_stub(lower,symbol);
    }
    if(symbol.starts_with("?_Rng_abort@")){
        for(const auto& provider:msvcp_mp_integer::providers)
            if(provider.dll==lower && provider.rng_abort(x86_)==symbol)return host_service_stub(lower,symbol);
        if(required)throw std::invalid_argument("隨機數中止函式的版本或架構不符");
        return GuestAddress{};
    }
    if((x86_ && symbol==msvcp_future::throw64) || (!x86_ && symbol==msvcp_future::throw32)){
        if(required)throw std::invalid_argument("future 例外入口架構不符");
        return GuestAddress{};
    }
    if(msvcp_future::message_family(symbol) || symbol.starts_with("?_MP_")){
        const auto routine=msvcp_future::message_family(symbol) ? msvcp_future::message_routine(lower,symbol,x86_) :
            msvcp_mp_integer::routine(lower,symbol,x86_);
        if(routine.empty()){
            if(required)throw std::invalid_argument("此 CRT 或架構未提供該數值查詢入口");
            return GuestAddress{};
        }
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=msvcp_numeric_lifetime::money_image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(std::string(routine))};
        }
        return host_service_stub(lower,symbol);
    }
    if(const auto* timer=concrt_timer::find(symbol)){
        const auto* provider=concrt_timer::provider(lower);
        if(!provider || !concrt_timer::supports(*timer,*provider) || symbol!=(x86_?timer->win32:timer->win64)){
            if(required)throw std::invalid_argument("此 CRT 或架構未提供該 ConcRT 計時器入口");
            return GuestAddress{};
        }
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=callback_return_.value+concrt_queue::image_offset;
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(std::string(concrt_timer::routine(*timer,*provider)))};
        }
        return host_service_stub(lower=="msvcr120_app.dll"?"msvcr120.dll":lower,symbol);
    }
    if(symbol==concrt_helpers::reverse_table){
        if(concrt_helpers::supplies_table(lower))
            return builtin_constant_address(lower=="msvcp120_app.dll"?"msvcp120.dll":lower,symbol);
        if(required)throw std::invalid_argument("此 CRT 未提供 ConcRT 位元反轉表");
        return GuestAddress{};
    }
    if(symbol==concrt_helpers::yield){
        if(concrt_resource::supported(lower) && (x86_ || lower!="msvcr100.dll"))
            return resolve_service("kernel32.dll","SwitchToThread",required,allow_resident);
        if(required)throw std::invalid_argument("此 CRT 或架構未提供 ConcRT 讓出執行入口");
        return GuestAddress{};
    }
    if(const auto* op=concrt_queue::vector_operation(symbol)){
        if(symbol!=(x86_?op->x86:op->x64) ||
           std::ranges::find(concrt_queue::container_providers,lower)==std::end(concrt_queue::container_providers)){
            if(required)throw std::invalid_argument("此 CRT 或架構未提供該 ConcRT 容器成員");
            return GuestAddress{};
        }
        if(!op->native.empty() && allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=callback_return_.value+concrt_queue::image_offset;
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(std::string(symbol))};
        }
        return host_service_stub("concrt140.dll",symbol);
    }
    if(symbol==concrt_helpers::oversubscribe){
        if(concrt_helpers::supports_context_wrapper(lower))
            return host_service_stub("concrt140.dll","?Oversubscribe@Context@Concurrency@@SAX_N@Z");
        if(required)throw std::invalid_argument("此 CRT 未提供私有 Context 超額訂閱入口");
        return GuestAddress{};
    }
    if(const auto* member=concrt_helpers::resident_member(symbol)){
        if(!member->supports(lower) || symbol!=(x86_?member->win32:member->win64)){
            if(required)throw std::invalid_argument("此 CRT 或架構未提供該 ConcRT 成員");
            return GuestAddress{};
        }
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=callback_return_.value+concrt_queue::image_offset;
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(std::string(member->routine))};
        }
        return host_service_stub("concrt140.dll",symbol);
    }
    if(const auto* assignment=concrt_helpers::assignment(symbol)){
        if(!concrt_resource::supported(lower) || (assignment->move && lower!="concrt140.dll") ||
           symbol!=(x86_?assignment->win32:assignment->win64)){
            if(required)throw std::invalid_argument("此 CRT 或架構未提供該 SpinWait 指派入口");
            return GuestAddress{};
        }
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=callback_return_.value+concrt_queue::image_offset;
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at("spin_wait_assign")};
        }
        return host_service_stub("concrt140.dll",symbol);
    }
    if(const auto* entry=concrt_resource::find(symbol)){
        if(!concrt_resource::supported(lower) || entry->symbol(x86_)!=symbol){
            if(required)throw std::invalid_argument("此模組或架構沒有該 ConcRT 資源管理入口");
            return GuestAddress{};
        }
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=callback_return_.value+concrt_queue::image_offset;
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(std::string(concrt_resource::routine(*entry,lower)))};
        }
        const auto owner=(entry->query==concrt_resource::Query::OsVersion && lower=="msvcr100.dll")?"msvcr100.dll":"concrt140.dll";
        return host_service_stub(owner,symbol);
    }
    if(const auto* type=concrt_exception::find(symbol)){
        const bool message=type->name(x86_,true)==symbol;
        if(!concrt_exception::provides(*type,lower) || (!message && type->name(x86_,false)!=symbol)){
            if(required)throw std::invalid_argument("此模組或架構沒有該 Concurrency 例外建構子");
            return GuestAddress{};
        }
        if(!message && allow_resident && trace_services_.empty() && !startup_profile::enabled())
            if(const auto entry=concrt_exception::constructor(runtime_.cxx_exceptions.image.base,*type))return GuestAddress{entry};
        return host_service_stub(concrt_exception::owner(*type),symbol);
    }
    if(symbol.starts_with("?CaptureCallstack@platform@details@Concurrency@@")){
        if(symbol!=concrt_queue::capture_name(lower,x86_)){
            if(required)throw std::invalid_argument("此版本或架構未提供該堆疊擷取入口");
            return GuestAddress{};
        }
        const auto base=callback_return_.value+concrt_queue::image_offset;
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled())
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(std::string(concrt_queue::capture_stack.native))};
        return host_service_stub(lower,symbol);
    }
    if(symbol==concrt_queue::legacy_thread_id){
        if(lower=="msvcp100.dll" || lower=="msvcp110.dll")
            return resolve_service("kernel32.dll","GetCurrentThreadId",required,allow_resident);
        if(required)throw std::invalid_argument("此 CRT 未提供該執行緒 ID 入口");
        return GuestAddress{};
    }
    if(concrt_queue::container_symbol(symbol)){
        const auto* entry=concrt_queue::container_binding(lower,symbol,x86_);
        if(!entry){
            if(required)throw std::invalid_argument("此 CRT 或架構未提供該 ConcRT 容器入口");
            return GuestAddress{};
        }
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=callback_return_.value+concrt_queue::image_offset;
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(std::string(entry->native))};
        }
        return host_service_stub(lower,symbol);
    }
    if(concrt_identity::family(symbol)){
        const auto routine=concrt_identity::routine(lower,symbol,x86_);
        if(routine.empty()){
            if(required)throw std::invalid_argument("此 CRT 或架構未提供該 ConcRT 識別碼入口");
            return GuestAddress{};
        }
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=callback_return_.value+concrt_queue::image_offset;
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(std::string(routine))};
        }
        return host_service_stub(concrt_identity::owner(lower),symbol);
    }
    if(msvcp_empty_base_assignment::family(symbol)){
        if(!msvcp_empty_base_assignment::supports(lower,stream_version,symbol,x86_)){
            if(required)throw std::invalid_argument("此 CRT 或架構未提供該基底賦值入口");
            return GuestAddress{};
        }
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=msvcp_collate::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at("facet_base_assign")};
        }
        return host_service_stub(lower,symbol);
    }
    if(const auto* e=msvcp_facet_base::find(stream_version,symbol,x86_)){
        const auto routine=msvcp_facet_base::routine(stream_version,e->op);
        if(allow_resident && !routine.empty() && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=msvcp_collate::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(routine)};
        }
        return host_service_stub(lower,symbol);
    }
    if(msvcp_facet_base::find(stream_version,symbol,!x86_)){
        if(required)throw std::invalid_argument("facet 成員與客體架構不符");
        return GuestAddress{};
    }
    if(const auto* e=msvcp_conversion_facets::find(stream_version,symbol,x86_)){
        const auto routine=msvcp_conversion_facets::routine(stream_version,e->kind,e->op);
        if(allow_resident && !routine.empty() && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=msvcp_conversion_facets::image_address(routine,x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(routine)};
        }
        return host_service_stub(lower,symbol);
    }
    if(msvcp_conversion_facets::find(stream_version,symbol,!x86_)){
        if(required)throw std::invalid_argument("codecvt 成員與客體架構不符");
        return GuestAddress{};
    }
    if(stream_version && (msvcp_time_lifetime::base_member(symbol,x86_) || msvcp_time_lifetime::base_member(symbol,!x86_))){
        if(const auto* e=msvcp_time_lifetime::base_member(symbol,x86_);e && (x86_ || (stream_version!=70 && stream_version!=71))){
            const auto base=msvcp_collate::image_address(x86_);
            if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at(msvcp_time_lifetime::base_routine(*e,lower))};
            }
            return host_service_stub(lower,symbol);
        }
        if(required)throw std::invalid_argument("time_base 成員與客體架構不符");
        return GuestAddress{};
    }
    if(stream_version && stream_version<100 && msvcp10_codecvt::facet_reference(symbol) && detail::builtin_arch_supported(lower,x86_))
        return resolve_service("msvcp100.dll",symbol,required,allow_resident);
    const auto* mutex=msvcp_mutex::find(symbol);
    const auto* mutex_module=mutex?msvcp_lockit::module(lower):nullptr;
    const auto* conversion=lower=="msvcp100.dll"?msvcp10_codecvt::find(symbol):nullptr;
    const auto* locale_value=msvcp_legacy_locale::member(stream_version,symbol);
    const auto* legacy_conversion=msvcp_legacy_codecvt::find(stream_version,symbol);
    const auto* wide_conversion=msvcp_legacy_cvt::find(stream_version,symbol);
    const auto cvt_id=msvcp_cvt_links::id(stream_version,symbol);
    const auto* cvt_file=msvcp_cvt_links::file(stream_version,symbol);
    const int file_kind=msvcp_cvt_links::locale_kind(stream_version,symbol);
    const auto* file_locale=file_kind<0?nullptr:
        &(stream_version==60?msvcp_cvt_links::embedded[file_kind]:msvcp_cvt_links::imbue[file_kind]);
    const auto* attachment=msvcp_locimp::attachment(stream_version,symbol);
    const auto* stream_cursor=stream_version?msvcp_streambuf::binding(symbol):nullptr;
    const auto* time_member=stream_version?msvcp_time_lifetime::binding(symbol,x86_):nullptr;
    const auto* punct_member=stream_version && stream_version<=90?msvcp_numpunct::binding(symbol,x86_):nullptr;
    const auto* image_base_owner=crt_search::image_base_operation(symbol)?crt_search::frame_owner(lower):nullptr;
    // 匯出別名與原函式適用相同的架構限制。解析器仍先查版本專屬實作，再套用共用別名。
    const auto crt_target=[](std::string_view name){
        static const std::map<std::string_view,std::string_view> aliases(
            std::begin(detail::crt_export_aliases),std::end(detail::crt_export_aliases));
        const auto it=aliases.find(name);
        return it==aliases.end()?name:it->second;
    };
    if((image_base_owner && !crt_search::exports_image_base(*image_base_owner,x86_)) ||
       !detail::builtin_arch_supported(lower,x86_) ||
       (x86_ && lower=="ws2_32.dll" && symbol=="WSCWriteProviderOrder32") ||
       (x86_ && lower=="ntdll.dll" && (wow64_work_list::win64_routine(symbol) || symbol=="RtlWow64GetThreadSelectorEntry")) ||
       (!x86_ && lower=="ntdll.dll" && (symbol.starts_with("NtWow64") || symbol.starts_with("ZwWow64")) &&
        (symbol.substr(7)=="GetNativeSystemInformation" || symbol.substr(7)=="IsProcessorFeaturePresent")) ||
       (!x86_ && (symbol=="__control87_2" || crt_x87::arithmetic(symbol))) ||
       (mutex_module && (!msvcp_mutex::supports(*mutex_module,*mutex,x86_) || (x86_?mutex->x86:mutex->x64)!=symbol)) ||
       (locale_value && (x86_?locale_value->win32:locale_value->win64)!=symbol) ||
       (legacy_conversion && (x86_?legacy_conversion->x86:legacy_conversion->x64)!=symbol) ||
       (wide_conversion && (x86_?wide_conversion->win32:wide_conversion->win64)!=symbol) ||
       (cvt_id>=0 && (x86_?msvcp_cvt_links::ids[cvt_id].x86:msvcp_cvt_links::ids[cvt_id].x64)!=symbol) ||
       (file_locale && (x86_?file_locale->x86:file_locale->x64)!=symbol) ||
       (cvt_file && (x86_?cvt_file->x86:cvt_file->x64)!=symbol) ||
       (attachment && (x86_?attachment->win32:attachment->win64)!=symbol) ||
       (stream_version==80 && !wide_conversion && msvcp_legacy_cvt::find(90,symbol)) ||
       (conversion && (x86_?conversion->x86:conversion->x64)!=symbol) ||
       (stream_version && msvcp_streamsize_manip::matches(symbol) && !msvcp_streamsize_manip::accepts(stream_version,x86_,symbol)) ||
       (msvcp_container::provider(lower) && msvcp_container::member(symbol,!x86_)) ||
       msvcp_tr2_files::binding(lower,symbol,!x86_) ||
       (!x86_ && (lower=="msvcr70.dll" || lower=="msvcr71.dll") &&
        (crt_nls::binding(lower,symbol) || crt_output_format::allocation_service(crt_target(symbol)) ||
         crt_output_format::new_handler_service(symbol) || symbol.starts_with("?_query_new_") ||
         symbol.starts_with("?_set_new_") || symbol=="?set_new_handler@@YAP6AXXZP6AXXZ@Z" ||
         symbol=="__CxxExceptionFilter" || symbol=="_cscanf" || symbol=="_cwscanf" || symbol=="_filbuf" || symbol=="_flsbuf")) ||
       (punct_member && !msvcp_numpunct::supports(*punct_member,stream_version,x86_)) ||
       (stream_version && stream_version<=90 && msvcp_numpunct::binding(symbol,!x86_)) ||
       (time_member && !msvcp_time_lifetime::supports(*time_member,stream_version,x86_)) ||
       (stream_version && msvcp_time_lifetime::binding(symbol,!x86_)) ||
       (stream_cursor && !msvcp_streambuf::supports(*stream_cursor,stream_version,x86_)) ||
       msvcp_streambuf::wrong_member_abi(stream_version,symbol,x86_) ||
       (stream_version>=120 && symbol.starts_with("??") &&
        (symbol.find("_UShinit@std@@")!=symbol.npos || symbol.find("_Winit@std@@")!=symbol.npos) &&
        (symbol.find("@@QEAA")!=symbol.npos)==x86_) ||
       (stream_version>=100 && msvcp_locale_ids::locale_query(symbol) && msvcp_locale_ids::win32_locale_query(symbol)!=x86_) ||
       (string_query && (string_query->x86!=x86_ || !msvcp90_string::exports_query(lower,*string_query))) ||
       (lower.starts_with("msvcp") && (msvcp_locale_ids::binding(symbol,!x86_) || msvcp_locale_vectors::member(symbol,!x86_))) ||
       msvcp_locinfo_lifetime::legacy_binding(detail::builtin_provider_family(lower),symbol,!x86_) ||
       (lower=="msvcp80.dll" && msvcp_locinfo_lifetime::legacy_binding("msvcp90.dll",symbol,x86_) && !msvcp_locinfo_lifetime::legacy_binding(lower,symbol,x86_)) ||
       (msvcp_locinfo_lifetime::provider(lower) && msvcp_locinfo_lifetime::binding(symbol,!x86_)) ||
       (lower.starts_with("msvcp") && (msvcp_timevec::binding(symbol,!x86_) || msvcp_time_get_order::binding(symbol,!x86_))) ||
       (lower.starts_with("msvcp") && (msvcp_locinfo_calendar::binding(symbol,!x86_) ||
        symbol==msvcp_locinfo_calendar::date_order_member(!x86_) || msvcp_locinfo_words::binding(symbol,!x86_))) ||
       (lower.starts_with("msvcp") && msvcp_yarn::member(symbol) && msvcp_yarn::win32_member(symbol)!=x86_) ||
       (lower.starts_with("msvcp") && msvcp90_stream::complex_stream(symbol) &&
        (x86_?symbol.find("@@YAAEAV")!=symbol.npos:symbol.find("@@YAAAV")!=symbol.npos)) ||
       ((lower=="msvcp60.dll" || lower=="msvcp80.dll" || lower=="msvcp90.dll") &&
        (symbol.find("@?$char_traits@")!=symbol.npos || symbol.find("?$_Ctraits@")!=symbol.npos ||
         symbol.find("?$complex@")!=symbol.npos || symbol.find("?$_Complex_base@")!=symbol.npos ||
         symbol.find("?$_String_val@")!=symbol.npos || symbol.find("?$allocator@")!=symbol.npos ||
         symbol.starts_with("??4?$char_traits@") || symbol.starts_with("??4?$_Allocator_base@") ||
         symbol.starts_with("??4_String_base@") || symbol.starts_with("??4?$_Locbase@")) &&
        msvcp_traits::wrong_traits_abi(symbol,x86_))){
        if(!required)return GuestAddress{};
        throw std::invalid_argument("內建 DLL 不支援目前客體架構："+lower);
    }
    if(angle_module(lower) && (!native_angle_ || !native_angle_->supports(symbol))){if(!required)return GuestAddress{};throw std::invalid_argument("ANGLE Metal 入口未啟用："+lower+"!"+std::string(symbol));}
    if(native_library_module(lower) && !native_libraries_.enabled(lower)){if(!required)return GuestAddress{};throw std::invalid_argument("原生函式庫代理未啟用："+lower+"!"+std::string(symbol));}
    if(const auto host=windows_api_set_host(lower);host!=lower)lower=host;
    if(const auto* p=msvcp_atexit::find(lower,symbol,x86_)){
        const auto base=msvcp_lockit::image_address(x86_);
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(p->registration)};
        }
        return host_service_stub(lower,symbol);
    }
    const auto* pointer_check=crt_output_format::pointer_check(lower,symbol,x86_);
    if(!pointer_check && crt_output_format::pointer_check(lower,symbol,!x86_)){
        if(required)throw std::invalid_argument("此 CRT 指標驗證入口不支援目前的客體架構");
        return GuestAddress{};
    }
    if(pointer_check || crt_output_format::has_package_query(lower,symbol)){
        const auto base=crt_output_format::image_address(x86_);
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(pointer_check?pointer_check->routine:crt_output_format::package_routine)};
        }
        return host_service_stub(lower,symbol);
    }
    if(const auto binding=crt_std_new::bind(lower,symbol,x86_);binding.owner){
        if(binding.routine.empty()){
            if(required)throw std::invalid_argument("此 CRT 版本或架構沒有該 C++ 配置多載");
            return GuestAddress{};
        }
        const auto base=crt_output_format::image_address(x86_);
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(binding.guest_name())};
        }
        return host_service_stub(binding.family(),symbol);
    }
    if(const auto* entry=crt_legacy_type_info::find(symbol)){
        const auto* owner=crt_search::frame_owner(lower);
        const bool versioned=owner && owner->bank<5;
        if(entry->is_static && (!versioned || entry->symbol(x86_)!=symbol)){
            if(required)throw std::invalid_argument("此 CRT 版本或客體架構沒有這個靜態 type_info 入口");
            return GuestAddress{};
        }
        if(versioned && entry->symbol(x86_)==symbol && entry->method!=crt_legacy_type_info::Method::NameWithoutRoot){
            if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
                const auto base=crt_search::image_address(x86_);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at(std::string(entry->routine))};
            }
            return host_service_stub(entry->is_static?std::string_view{lower}:std::string_view{"crt"},symbol);
        }
    }
    if(symbol.starts_with('#')){
        const auto name=detail::numbered_export(detail::builtin_data_or_forwarder_ordinals(lower),symbol);
        if(!name.empty())symbol=name;
    }
    if(const auto* e=msvcp_ctype_lifetime::find(stream_version,symbol,x86_)){
        static const bool guest=[] {const auto* v=std::getenv("X64ARM_GUEST_CPP_STREAMS");return !v || std::string_view(v)!="0";}();
        if(e->op==msvcp_ctype_lifetime::Op::Category && allow_resident && guest && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=msvcp_classic::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
                auto name="ctype_category"+std::to_string(stream_version);
                if(stream_version!=60)name+="dgw"[static_cast<unsigned>(e->kind)-1];
                return GuestAddress{base+image->second.export_names.at(name)};
            }
        }
        return host_service_stub(lower,symbol);
    }
    if(msvcp_ctype_lifetime::find(stream_version,symbol,!x86_) || msvcp_ctype_lifetime::modern_member(stream_version,symbol,!x86_) ||
       (stream_version==80 && msvcp_ctype_lifetime::find(90,symbol,x86_))){
        if(required)throw std::invalid_argument("此 CRT 或客體架構未提供該 ctype 入口");
        return GuestAddress{};
    }
    if((lower=="msvcp110.dll" || lower=="msvcp120.dll" || lower=="msvcp140.dll") &&
       std::ranges::find(msvcp_ctype_lifetime::tables,symbol)!=msvcp_ctype_lifetime::tables.end())
        return builtin_constant_address(lower,symbol);
    const auto* classic_locale=msvcp_classic::exported(stream_version,symbol,x86_);
    if(classic_locale && lower!="msvcp120_app.dll" && lower!="msvcp_win.dll"){
        static const bool guest=[] {const auto* value=std::getenv("X64ARM_GUEST_CPP_STREAMS");return !value || std::string_view(value)!="0";}();
        if(allow_resident && guest && !classic_locale->resident.empty() && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=msvcp_classic::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(std::string(classic_locale->resident)+std::to_string(stream_version))};
        }
        return host_service_stub(lower,symbol);
    }
    if(!classic_locale && msvcp_classic::exported(stream_version,symbol,!x86_)){
        if(required)throw std::invalid_argument("locale 入口與客體架構不符");
        return GuestAddress{};
    }
    if(stream_version==80)if(const auto* binding=msvcp_locale_ids::binding(symbol,x86_);
            binding && (binding->method==msvcp_locale_ids::Method::convert || binding->method==msvcp_locale_ids::Method::counter_address))
        return host_service_stub(lower,symbol);
    if(wide_conversion || cvt_file || file_locale || cvt_id>=0){
        const std::string imbue=file_locale?"file_cvt"+std::to_string(stream_version)+"_"+std::to_string(file_kind):std::string{};
        const auto routine=file_locale?std::string_view(imbue):cvt_file?std::string_view("init_file_codecvt"):cvt_id>=0?
            msvcp_cvt_links::ids[cvt_id].routines[stream_version==90]:
            msvcp_legacy_cvt::routine(wide_conversion->op,stream_version);
        static const bool enabled=[] {const auto v=std::getenv("X64ARM_GUEST_CPP_STREAMS");return !v || std::string_view(v)!="0";}();
        if(!routine.empty() && allow_resident && enabled && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=file_locale?msvcp_classic::image_address(x86_):msvcp_numeric_dispatch::base_image_address(x86_);
            if(const auto img=runtime_.builtin_images.find(base);img!=runtime_.builtin_images.end())
                return GuestAddress{base+img->second.export_names.at(std::string(routine))};
        }
        if(auto target=host_service_stub(lower,symbol);target.value)return target;
    }
    if(locale_value || legacy_conversion){
        static const bool enabled=[] {const auto* value=std::getenv("X64ARM_GUEST_CPP_STREAMS");return !value || std::string_view(value)!="0";}();
        if(allow_resident && enabled && trace_services_.empty() && !startup_profile::enabled()){
            const bool name=locale_value && locale_value->operation==msvcp_legacy_locale::Operation::Name;
            const auto base=name?msvcp90_string::image_address(x86_):msvcp_numeric_dispatch::base_image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(std::string(locale_value?
                    msvcp_legacy_locale::routine(stream_version,*locale_value):msvcp_legacy_codecvt::routine(stream_version,*legacy_conversion)))};
        }
        if(auto target=host_service_stub(lower,symbol);target.value)return target;
    }
    if(!x86_ && !crt_search::legacy_init_delete(lower,symbol).empty()){
        if(required)throw std::invalid_argument("此舊版 CRT 解構入口僅適用 Win32");
        return GuestAddress{};
    }
    if(crt_search::seh_unwind_symbol(symbol) && (!x86_ || crt_search::seh_unwind_target(lower,symbol).empty())){
        if(required)throw std::invalid_argument("此模組或架構未提供 Win32 CRT 展開入口");
        return GuestAddress{};
    }
    if(x86_ && lower=="vcruntime140.dll" && (symbol=="__C_specific_handler_noexcept" || symbol=="__C_specific_handler")){
        if(required)throw std::invalid_argument("此 VCRuntime 例外處理入口僅適用 Win64");
        return GuestAddress{};
    }
    if(!x86_ && symbol=="_chkesp"){
        if(required)throw std::invalid_argument("ESP 檢查入口僅適用 Win32");
        return GuestAddress{};
    }
    if(!x86_ && symbol=="_EH_prolog"){
        if(required)throw std::invalid_argument("此 CRT 例外框架入口僅適用 Win32");
        return GuestAddress{};
    }
    if(crt_search::local_unwind_symbol(symbol) && crt_search::nlg_owner(lower) && lower!="vcruntime140_1.dll"){
        if(x86_)return host_service_stub(lower,symbol);
        if(required)throw std::invalid_argument("此 CRT 展開入口僅適用 Win32");
        return GuestAddress{};
    }
    if(crt_search::nlg_symbol(symbol) && crt_search::nlg_owner(lower)){
        const auto entry=crt_search::nlg_target(lower,symbol,x86_);
        if(entry.empty()){
            if(required)throw std::invalid_argument("此 CRT 跳轉通知名稱與架構不符");
            return GuestAddress{};
        }
        // 匯出的偵錯標籤須與例外路徑執行的 PC 相同，包括服務追蹤模式。
        const auto base=crt_search::image_address(x86_);
        if(allow_resident)if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
            return GuestAddress{base+image->second.export_names.at(entry)};
        return host_service_stub(lower,symbol);
    }
    if(symbol==crt_output_format::new_handler_integer(!x86_)){
        if(required)throw std::invalid_argument("此 CRT 配置處理器多載與客體架構不符");
        return GuestAddress{};
    }
    const bool translator_int=symbol==crt_search::se_translator_integer(true) || symbol==crt_search::se_translator_integer(false);
    if(translator_int || symbol=="_set_se_translator" || symbol==crt_search::se_translator_pointer(x86_)){
        const auto* owner=crt_search::frame_owner(lower);
        if(owner && owner->bank<5 && (!translator_int || symbol==crt_search::se_translator_integer(x86_))){
            const auto base=crt_search::image_address(x86_);
            if(allow_resident && trace_services_.empty() && !startup_profile::enabled())
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at(std::string(owner->prefix)+(translator_int?"SetSeTranslatorInt":"SetSeTranslator"))};
            return host_service_stub(lower,translator_int?symbol:std::string_view{"_set_se_translator"});
        }
        if(translator_int){
            if(required)throw std::invalid_argument("此 CRT 版本或架構未提供整數 SEH 轉譯器入口");
            return GuestAddress{};
        }
    }
    if(const auto* op=crt_search::termination_operation(symbol)){
        const auto* owner=crt_search::termination_owner(lower);
        if(owner && crt_search::exports_termination(*owner,*op)){
            if(!x86_ && owner->bank>=7){
                if(required)throw std::invalid_argument("此 CRT 終止處理入口只支援 Win32");
                return GuestAddress{};
            }
            const auto base=crt_search::image_address(x86_);
            const auto image=runtime_.builtin_images.find(base);
            if(allow_resident && trace_services_.empty() && !startup_profile::enabled() && image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(std::string(owner->prefix)+std::string(op->routine))};
            return host_service_stub(owner->dll,symbol);
        }
    }
    for(const auto& forwarder:detail::builtin_forwarders(lower)){
        if(const auto name=forwarder.destination(symbol,x86_);!name.empty()){
            if(const auto target=resolve_service(forwarder.target,name,false,allow_resident);target.value)return target;
            break;
        }
    }
    const bool resident_mutex=mutex_module && !mutex->resident.empty();
    if(msvcp_fiopen::family(symbol)){
        if(msvcp_fiopen::find(lower,symbol,x86_))return host_service_stub(lower,symbol);
        if(required)throw std::invalid_argument("此 CRT 版本或架構未提供該檔案開啟入口");
        return GuestAddress{};
    }
    if(symbol.starts_with("?_BADOFF") || symbol.starts_with("?_Fpz")){
        if(msvcp_position_cells::has_accessors(lower))
            for(const auto& entry:msvcp_position_cells::accessors)
                if(symbol==entry.getter(x86_))return host_service_stub(lower,symbol);
        if(detail::builtin_arch_supported(lower,x86_)){
            if(const auto cell=builtin_constant_address(lower,symbol);cell.value)return cell;
        }
        if(required)throw std::invalid_argument("此串流位置匯出與 CRT 或客體架構不符");
        return GuestAddress{};
    }
    if(resident_mutex || (conversion && !conversion->resident.empty()) || (stream_version && msvcp_streamsize_manip::matches(symbol))){
        static const bool resident=[] {const auto* value=std::getenv("X64ARM_GUEST_CPP_STREAMS");return !value || std::string_view(value)!="0";}();
        if(allow_resident && resident && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=conversion?msvcp_numeric_dispatch::base_image_address(x86_):msvcp_lockit::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
                const auto routine=resident_mutex?mutex->resident:conversion?conversion->resident:msvcp_streamsize_manip::routine(stream_version,symbol);
                if(const auto entry=image->second.export_names.find(std::string(routine));entry!=image->second.export_names.end())
                    return GuestAddress{base+entry->second};
            }
        }
        if(auto target=host_service_stub(lower,symbol);target.value)return target;
    }
    if(stream_version)if(const auto* entry=msvcp_timevec::binding(symbol,x86_)){
        if(entry->method==msvcp_timevec::Method::Names || entry->method==msvcp_timevec::Method::WideNames)
            if(auto target=host_service_stub(lower,symbol);target.value)return target;
    }
    if(const auto* power=msvcp_xprec::decimal(symbol)){
        if(power->spelling(lower,x86_)!=symbol){
            if(required)throw std::invalid_argument("此版本或客體架構沒有該十進位冪次入口");
            return GuestAddress{};
        }
        const auto base=msvcp_float::image_address(x86_);
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            const auto entry=symbol==power->words?power->word_routine:power->scalar_routine;
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(std::string(entry))};
        }
        return host_service_stub(lower,symbol);
    }
    if(const auto* xp=msvcp_xprec::find(lower,symbol)){
        const auto base=msvcp_float::image_address(x86_);
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled()){
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(std::string(xp->routine))};
        }
        return host_service_stub(lower,symbol);
    }
    if(msvcp_tss::provides(lower,symbol)){
        const auto base=msvcp_lockit::image_address(x86_);
        if(allow_resident)if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
            return GuestAddress{base+image->second.export_names.at(std::string(symbol))};
        return host_service_stub(lower,symbol);
    }
    if (allow_resident) if (const auto* entry=crt_nls::binding(lower,symbol)) {
        const auto base=msvcp_lockit::image_address(x86_);
        if (const auto image=runtime_.builtin_images.find(base); image!=runtime_.builtin_images.end())
            return GuestAddress{base+image->second.export_names.at(entry->routine)};
    }
    if(symbol.find("?$collate@")!=symbol.npos){
        for(const auto& entry:msvcp_collate::entries){
            if(entry.name(x86_)!=symbol || !entry.supports(stream_version,x86_))continue;
            const auto base=msvcp_collate::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(entry.routine(stream_version))};
        }
    }
    if(symbol.find("messages@")!=symbol.npos || symbol.find("messages_base@")!=symbol.npos){
        for(const auto& entry:msvcp_messages::entries){
            if(entry.name(x86_)!=symbol || !entry.supports(stream_version,x86_))continue;
            const auto base=msvcp_numeric_lifetime::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(entry.routine(stream_version))};
        }
    }
    if(stream_version && stream_version<=110){
        const auto* life=msvcp_numeric_lifetime::find(symbol,x86_);
        if(life && msvcp_numeric_lifetime::supports(*life,stream_version,x86_)){
            const auto base=life->op>=msvcp_numeric_lifetime::Op::PutField?msvcp_numeric_lifetime::money_image_address(x86_):msvcp_numeric_lifetime::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(msvcp_numeric_lifetime::routine(*life,stream_version))};
        }
        if(life || msvcp_numeric_lifetime::find(symbol,!x86_)){
            if(!required)return GuestAddress{};
            throw std::invalid_argument("數值 facet 生命週期不適用於此 CRT 或架構："+lower);
        }
    }
    if(punct_member && punct_member->op==msvcp_numpunct::Op::Category && allow_resident){
        const auto base=msvcp_numeric_dispatch::image_address(x86_);
        if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
            const auto& families=msvcp_time_lifetime::families;
            const auto row=std::ranges::find(families,lower)-std::begin(families);
            const auto fn=row?"punct_cat"+std::to_string(row)+std::to_string(punct_member->kind):"punct_category60";
            return GuestAddress{base+image->second.export_names.at(fn)};
        }
    }
    if(time_member && (time_member->op==msvcp_time_lifetime::Op::Category || time_member->op==msvcp_time_lifetime::Op::Format) && allow_resident){
        const auto base=msvcp_numeric_dispatch::image_address(x86_);
        if(auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
            const auto& families=msvcp_time_lifetime::families;
            const auto row=std::ranges::find(families,lower)-std::begin(families);
            const auto prefix=time_member->op==msvcp_time_lifetime::Op::Format?"pf":msvcp_time_lifetime::output(symbol)?"pc":"tc";
            const auto fn=!row && time_member->op==msvcp_time_lifetime::Op::Category?"time_category60":prefix+std::to_string(row)+std::to_string(time_member->kind);
            return GuestAddress{base+image->second.export_names.at(fn)};
        }
    }
    if(symbol.starts_with("?_Hexdig@?$num_get@")){
        for(const auto& entry:msvcp_num_get::hex_digits(lower)){
            if(symbol!=entry.name.symbol(x86_))continue;
            const auto base=msvcp_lockit::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(entry.routine)};
        }
        if(!required)return GuestAddress{};
        throw std::invalid_argument("數值解析成員不適用於此模組或架構："+lower);
    }
    if(symbol.starts_with("?_Put@?$money_put@") || symbol.starts_with("?_Rep@?$money_put@") ||
       symbol.starts_with("?_Fput@?$num_put@") || symbol.starts_with("?_Iput@?$num_put@") || symbol.starts_with("?_Put@?$num_put@") || symbol.starts_with("?_Putc@?$num_put@") ||
       symbol.starts_with("?_Rep@?$num_put@") || symbol.starts_with("?_Putgrouped@?$num_put@")){
        if(const auto* module=msvcp_lockit::module(lower)){
            for(const auto& entry:msvcp_num_put_output::entries){
                if(symbol!=(x86_?entry.x86:entry.x64) || !msvcp_num_put_output::supports(*module,entry,x86_))continue;
                const bool field=entry.op==msvcp_num_put_output::Op::Integer || entry.op==msvcp_num_put_output::Op::Floating;
                const bool money=entry.op==msvcp_num_put_output::Op::MoneySpan || entry.op==msvcp_num_put_output::Op::MoneyRepeat;
                const auto base=money && module->version>=80?msvcp_numeric_lifetime::image_address(x86_):
                    field?msvcp_numeric_dispatch::image_address(x86_):msvcp_lockit::image_address(x86_);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at(msvcp_num_put_output::routine(*module,entry))};
            }
            if(!required)return GuestAddress{};
            throw std::invalid_argument("數值輸出方法不適用於此模組或架構："+lower);
        }
    }
    if(symbol.starts_with("?put@?$time_put@") ||
       (symbol.starts_with("?get_") && symbol.find("@?$time_get@")!=symbol.npos) ||
       symbol.starts_with("?do_get_time@?$time_get@") || symbol.starts_with("?do_get_year@?$time_get@") ||
       symbol.starts_with("?do_get_weekday@?$time_get@") || symbol.starts_with("?do_get_monthname@?$time_get@") ||
       symbol.starts_with("?do_get_date@?$time_get@") || symbol.starts_with("?do_get@?$time_get@") ||
       symbol.starts_with("?_Getfmt@?$time_get@") || symbol.starts_with("?_Getint@?$time_get@") || symbol.starts_with("?get@?$time_get@")){
        if(const auto* module=msvcp_lockit::module(lower)){
            for(const auto& entry:msvcp_time_get_fields::entries){
                if(symbol!=(x86_?entry.x86:entry.x64) || !msvcp_time_get_fields::supports(*module,entry,x86_))continue;
                const auto base=msvcp_numeric_dispatch::image_address(x86_);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at(msvcp_time_get_fields::routine(*module,entry))};
            }
            if(!required)return GuestAddress{};
            throw std::invalid_argument("時間欄位成員不適用於此模組或架構："+lower);
        }
    }
    if(stream_version && (symbol.starts_with("?_Getifld@?$num_get@") || symbol.starts_with("?_Getffld@?$num_get@") || symbol.starts_with("?_Getffldx@?$num_get@"))){
        const auto field_routine=[&](const auto& fields,auto base,auto prefix)->GuestAddress{
            for(const auto& field:fields){
                if(field.name.symbol(x86_)!=symbol || !msvcp_num_get::supports(field,stream_version,x86_))continue;
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
                    const auto fn=prefix(field)+std::to_string(stream_version)+"_"+std::to_string(field.kind);
                    return GuestAddress{base+image->second.export_names.at(fn)};
                }
            }
            return GuestAddress{};
        };
        const auto address=symbol.starts_with("?_Getifld")?
            field_routine(msvcp_num_get::integer_fields,msvcp_numeric_dispatch::image_address(x86_),[](const auto&){return "nf";}):
            field_routine(msvcp_num_get::float_fields,msvcp_iostream::image_address(x86_),[](const auto& f){return f.hex?"fx":"ff";});
        if(address.value || !required)return address;
        throw std::invalid_argument("數值輸入欄位不適用於此 CRT 或架構："+lower);
    }
    if(symbol.find("@?$numpunct@")!=symbol.npos || symbol.find("@?$_Mpunct@")!=symbol.npos){
        if(const auto* module=msvcp_lockit::module(lower);module && module->version<=90){
            const auto entries=symbol.find("@?$_Mpunct@")!=symbol.npos?std::span<const msvcp_numpunct::Entry>{msvcp_numpunct::money_entries}:
                std::span<const msvcp_numpunct::Entry>{msvcp_numpunct::entries};
            for(const auto& entry:entries){
                if(symbol!=entry.x86 && symbol!=entry.x64)continue;
                if(symbol==(x86_?entry.x86:entry.x64) && msvcp_numpunct::supports(*module,entry,x86_)){
                    const auto base=msvcp_numeric_dispatch::image_address(x86_);
                    if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                        return GuestAddress{base+image->second.export_names.at(std::string(module->version==60?entry.shared:entry.small))};
                }
                if(!required)return GuestAddress{};
                throw std::invalid_argument("數值標點成員不適用於此模組或架構："+lower);
            }
        }
    }
    if(symbol.starts_with("?do_put@?$num_put@") || symbol.starts_with("?do_get@?$num_get@")){
        if(const auto* module=msvcp_lockit::module(lower);module && module->version<=110){
            for(const auto& entry:msvcp_numeric_dispatch::entries){
                if(symbol!=(x86_?entry.base_x86:entry.base_x64) || !msvcp_numeric_dispatch::base_supports(*module,entry,x86_))continue;
                const auto base=entry.value_abi.empty()?msvcp_iostream::image_address(x86_):msvcp_numeric_dispatch::base_image_address(x86_);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at(msvcp_numeric_dispatch::base_routine(*module,entry))};
            }
        }
    }
    if(symbol.starts_with("?get@?$money_get@") || symbol.starts_with("?put@?$money_put@")){
        if(const auto* module=msvcp_lockit::module(lower);module && module->version<=90){
            for(const auto& entry:msvcp_numeric_dispatch::money_entries){
                if(symbol!=(x86_?entry.x86:entry.x64) || !msvcp_numeric_dispatch::supports(*module,entry,x86_))continue;
                const auto base=msvcp_numeric_dispatch::image_address(x86_);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at(msvcp_numeric_dispatch::routine(*module,entry))};
            }
            if(!required)return GuestAddress{};
            throw std::invalid_argument("貨幣 facet 的公開成員不適用於此模組或架構："+lower);
        }
    }
    if(symbol.starts_with("?put@?$num_put@") || symbol.starts_with("?get@?$num_get@")){
        if(const auto* module=msvcp_lockit::module(lower)){
            for(const auto& entry:msvcp_numeric_dispatch::entries){
                if(symbol!=(x86_?entry.x86:entry.x64) || !msvcp_numeric_dispatch::supports(*module,entry,x86_))continue;
                const auto base=msvcp_numeric_dispatch::image_address(x86_);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at(msvcp_numeric_dispatch::routine(*module,entry,x86_))};
            }
            if(!required)return GuestAddress{};
            throw std::invalid_argument("數值 facet 的公開成員不適用於此模組或架構："+lower);
        }
    }
    if(symbol.starts_with("?_Ifmt@?$num_put@") || symbol.starts_with("?_Ffmt@?$num_put@")){
        if(const auto* module=msvcp_lockit::module(lower)){
            for(const auto& entry:msvcp_num_put_formats::entries){
                if(symbol!=(x86_?entry.x86:entry.x64) || !msvcp_num_put_formats::supports(*module,entry,x86_))continue;
                const auto base=msvcp_lockit::image_address(x86_);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at(std::string(msvcp_num_put_formats::routine(*module,entry)))};
            }
            if(!required)return GuestAddress{};
            throw std::invalid_argument("STL 數值格式入口不適用於此模組或架構："+lower);
        }
    }
    if(symbol.find("@?$ctype@")!=symbol.npos){
        if(const auto* module=msvcp_lockit::module(lower);module && !module->managed){
            const auto* entry=msvcp_ctype::binding(symbol,x86_);
            if(entry && msvcp_ctype::supports(*module,*entry,x86_)){
                if(module->version==60 && (entry->old.starts_with("guest_ctype_wide_do_widen") || entry->old.starts_with("guest_ctype_wide_do_narrow"))){
                    const auto base=msvcp_classic::image_address(x86_);
                    const auto method=entry->old.substr(std::string_view("guest_ctype_wide_").size());
                    const auto key="ctype60_"+std::string(method.substr(0,method.size()-4));
                    if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                        return GuestAddress{base+image->second.export_names.at(key)};
                }
                const auto base=msvcp_lockit::image_address(x86_);
                if(const auto found=runtime_.builtin_images.find(base);found!=runtime_.builtin_images.end())
                    return GuestAddress{base+found->second.export_names.at(std::string(msvcp_ctype::target(*entry,module->version)))};
            }
            if(msvcp_ctype::binding(symbol,!x86_) || symbol==(x86_?"?table_size@?$ctype@D@std@@2_KB":"?table_size@?$ctype@D@std@@2IB")){
                if(!required)return GuestAddress{};
                throw std::invalid_argument("STL 字元分類入口的架構不符："+lower);
            }
        }
    }
    if(lower.starts_with("msvc") && (symbol.find("_Lockit@std@@")!=symbol.npos || symbol.find("_Init_locks@std@@")!=symbol.npos)){
        if(const auto* module=msvcp_lockit::module(lower)){
            const auto base=msvcp_lockit::image_address(x86_);
            const auto image=runtime_.builtin_images.find(base);
            if(image!=runtime_.builtin_images.end())for(const auto& e:msvcp_lockit::entries){
                if(symbol==(x86_?e.win32:e.win64) && msvcp_lockit::supports(*module,e,x86_))
                    return GuestAddress{base+image->second.export_names.at(msvcp_lockit::routine(*module,e))};
            }
            if(!required)return GuestAddress{};
            throw std::invalid_argument("目前模組或架構未提供此 STL 鎖入口："+lower+"!"+std::string(symbol));
        }
    }
    // 預設串流建構子持有本模組的全域語系，不能經共用提供者切換 CRT。
    if(stream_version && stream_version<100 && symbol.starts_with("??0?$basic_streambuf@") &&
       symbol.ends_with("@XZ") && msvcp_streambuf::member_binding(stream_version,symbol))
        return host_service_stub(lower,symbol);
    // VC8 的 facet 使用自身的 PE 虛擬表，與 VC9 亦有不同的建構 ABI。
    if((time_member || punct_member) && lower=="msvcp80.dll")return host_service_stub(lower,symbol);
    if(const auto family=detail::builtin_provider_export_family(lower,symbol);family!=lower &&
       (!string_query || msvcp90_string::exports_query(family,*string_query))){
        // 共用函式實作的 DLL 仍擁有自己的 PE 資料位址，例如 VC8 的 basic_string::npos。
        if(const auto data=builtin_constant_address(lower,symbol);data.value)return data;
        lower=family;
    }
    if(x86_ && (lower=="x3daudio1_0.dll" || lower=="x3daudio1_1.dll" || lower=="x3daudio1_2.dll") &&
       (symbol=="X3DAudioInitialize" || symbol=="X3DAudioCalculate")){
        if(!required)return GuestAddress{};
        throw std::invalid_argument("舊版 Win32 X3DAudio 使用修飾的 stdcall 匯出名稱");
    }
    if(x86_ && lower=="combase.dll" && symbol.ends_with("64") &&
       (symbol.starts_with("WdtpInterfacePointer_User") || symbol.starts_with("HSTRING_User"))){
        if(!required)return GuestAddress{};
        throw std::invalid_argument("此 COM 封送入口僅供 Win64 使用");
    }
    if(symbol.starts_with('#')){
        const auto table=detail::builtin_numbered_exports(lower);
        if(!table.empty()){
            const auto destination=detail::numbered_export(table,symbol);
            if(destination.empty()){
                if(!required)return GuestAddress{};
                throw std::invalid_argument("未支援的 PE import："+lower+"!"+std::string(symbol));
            }
            // 序號與名稱使用同一次解析規則，包含 DLL 轉送與該 ABI 的常駐入口。
            return resolve_service(lower,destination,required,allow_resident);
        }
    }
    if(lower=="ntdll.dll" && symbol.starts_with("Zw")){const auto native=std::string("Nt")+std::string(symbol.substr(2));if(const auto target=resolve_service(lower,native,false,allow_resident);target.value)return target; }
    if(const auto bindings=detail::msvc_exception_bindings(lower,symbol);!bindings.empty()){
        for(const auto& entry:bindings)if(entry.supports(x86_)){
            if(entry.operation==detail::MsvcExceptionOperation::Vtable)
                return GuestAddress{runtime_.cxx_exceptions.vtable[static_cast<unsigned>(entry.type)]};
            if(entry.operation==detail::MsvcExceptionOperation::What && allow_resident && runtime_.cxx_exceptions.image.entry)
                return GuestAddress{runtime_.cxx_exceptions.image.entry};
            if(entry.operation==detail::MsvcExceptionOperation::StringWhat && allow_resident && runtime_.cxx_exceptions.vc6_string_what)
                return GuestAddress{runtime_.cxx_exceptions.vc6_string_what};
            return host_service_stub(lower,symbol);
        }
        if(!required)return GuestAddress{0};
        throw std::invalid_argument("例外物件成員不支援目前客體架構："+lower+"!"+std::string(symbol));
    }
    if(msvcp_numeric::provider(lower)){
        const auto* legacy=msvcp_numeric::function(symbol);
        const auto* modern=msvcp_numeric::modern_function(symbol);
        if((legacy && legacy->assignment && legacy->x86!=x86_) ||
           (modern && !modern->lowest && modern->x86!=x86_)){
            if(!required)return GuestAddress{};
            throw std::invalid_argument("數值極限成員不支援目前客體 ABI");
        }
    }
    if(lower=="oleaut32.dll" && symbol.starts_with('#')) {
        unsigned ordinal=0;
        for(const auto c:symbol.substr(1)){if(c<'0' || c>'9' || ordinal>6553){if(!required)return GuestAddress{};throw std::invalid_argument("OLE ordinal 不合法");}ordinal=ordinal*10+static_cast<unsigned>(c-'0');}
        if(ordinal>65535){if(!required)return GuestAddress{};throw std::invalid_argument("OLE ordinal 不合法");}
        const auto named=ole_ordinal_name(static_cast<std::uint16_t>(ordinal));if(!named.empty())symbol=named;
    }
    static const auto aliases=[] {
        std::map<std::pair<std::string_view,std::string_view>,const detail::ServiceExportAlias*> index;
        for(const auto& alias:detail::service_export_aliases)index.emplace(std::pair{alias.family,alias.symbol},&alias);
        return index;
    }();
    // wsock32 其餘名稱與 ws2_32 共用；只有 wsock32 自己登錄的別名（#1141／#1142、mswsock 轉送、舊版 inet_network）另行解析。
    const auto alias_family=lower=="wsock32.dll" && !aliases.contains({std::string_view{"wsock32.dll"},symbol})?std::string_view{"ws2_32.dll"}:std::string_view{lower};
    // 核心 Ex 等匯出也可指向另一個公開別名；每一層都須適用目前的客體 ABI。
    std::size_t alias_hops=0;
    for(auto found=aliases.find({alias_family,symbol});found!=aliases.end() && found->second->supports(x86_);
        found=aliases.find({lower,symbol})){
        if(++alias_hops>aliases.size()){
            if(required)throw std::invalid_argument("內建匯出別名形成循環");
            return GuestAddress{};
        }
        const auto& alias=*found->second;lower=alias.target_family;symbol=alias.target_symbol;
        // STL mutex 的常駐選擇在別名展開之前；轉送到同一個解析流程也保留宿主追蹤。
        if(msvcp_mutex::find(symbol))return resolve_service(lower,symbol,required,allow_resident);
    }
    if(allow_resident && lower=="shell32.dll" && (symbol.starts_with("SH") || symbol=="CIDLData_CreateFromIDArray")){
        const auto base=propsys_bag_base(x86_);
        if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
            if(const auto entry=image->second.export_names.find("Guest"+std::string(symbol));entry!=image->second.export_names.end())
                return GuestAddress{base+entry->second};
    }
    if(lower=="internal-bluetooth-sdp" || (allow_resident && trace_services_.empty() && !startup_profile::enabled() &&
            (lower=="bthprops.cpl" || lower=="bluetoothapis.dll") && symbol.starts_with("BluetoothSdp"))){
        const auto base=bluetooth_sdp_base(x86_);
        if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
            if(const auto entry=image->second.export_names.find("Guest"+std::string(symbol));entry!=image->second.export_names.end())
                return GuestAddress{base+entry->second};
    }
    const bool property_wire=allow_resident && lower=="ole32.dll" && trace_services_.empty() && !startup_profile::enabled() &&
        (symbol=="StgConvertPropertyToVariant" || symbol=="StgConvertVariantToProperty");
    if(property_wire || lower=="internal-propsys-scalar" || lower=="internal-propsys-bag" || lower=="internal-propsys-memstore" || (allow_resident && lower=="propsys.dll" && (symbol.starts_with("PropVariantTo") || symbol=="PropVariantGetStringElem"))){
        const auto base=lower=="internal-propsys-memstore"?propsys_memstore_base(x86_):
                        lower=="internal-propsys-bag"?propsys_bag_base(x86_):propsys_scalar_base(x86_);
        if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
            const auto routine=property_wire || lower=="propsys.dll"?"Read"+std::string(symbol):std::string(symbol);
            if(const auto entry=image->second.export_names.find(routine);entry!=image->second.export_names.end())
                return GuestAddress{base+entry->second};
        }
    }
    if(lower=="internal-comctl-array"){
        const auto base=callback_return_.value+comctl_array_offset;
        if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
            if(const auto entry=image->second.export_names.find(std::string(symbol));entry!=image->second.export_names.end())
                return GuestAddress{base+entry->second};
    }
    const bool spool_pack=lower=="spoolss.dll" && symbol=="PackStrings";
    const bool pdh_parse=lower=="pdh.dll" && symbol.starts_with("PdhParse");
    const bool shell_integer=lower=="shell32.dll" && (symbol=="Int64ToString" || symbol=="LargeIntegerToString");
    if(allow_resident && (spool_pack || pdh_parse || shell_integer || (lower=="shlwapi.dll" && symbol.starts_with("Str")))){
        const auto base=shell_scan::image_address(x86_);
        if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
            const auto routine=spool_pack?"SpoolPackStrings":"Scan"+std::string(symbol);
            if(const auto entry=image->second.export_names.find(routine);entry!=image->second.export_names.end())
                return GuestAddress{base+entry->second};
        }
    }
    if (lower == "wsock32.dll") lower = "ws2_32.dll";
    if((lower=="x3daudio1_0.dll" || lower=="x3daudio1_7.dll") && symbol=="X3DAudioInitialize"){
        if(const auto image=runtime_.builtin_images.find(callback_return_.value+xaudio_lowering::image_offset);
           image!=runtime_.builtin_images.end()){
            const auto routine=lower=="x3daudio1_0.dll"?"SpatialInitializeStdcall":"SpatialInitializeCdecl";
            if(const auto entry=image->second.export_names.find(routine);entry!=image->second.export_names.end())
                return GuestAddress{image->first+entry->second};
        }
    }
    if(d3dx_guest_export(lower,symbol)){
        if(const auto image=runtime_.builtin_images.find(callback_return_.value+d3dx_thread_pump_offset);
            image!=runtime_.builtin_images.end()){
            if(const auto entry=image->second.export_names.find(std::string(symbol));
                entry!=image->second.export_names.end())return GuestAddress{image->first+entry->second};
        }
    }
    if(allow_resident && lower=="iphlpapi.dll" && (symbol=="IcmpParseReplies" || symbol=="Icmp6ParseReplies")){
        static const bool enabled=[] {const auto* value=std::getenv("X64ARM_GUEST_ICMP_REPLIES");return !value || std::string_view(value)!="0";}();
        if(enabled)if(const auto target=guest_thread_routine(symbol);target.value)return target;
    }
    if(lower=="ntdll.dll" && (symbol=="RtlRunEncodeUnicodeString" || symbol=="RtlRunDecodeUnicodeString")){
        const auto target=guest_thread_routine(symbol);
        if(target.value)return target;
    }
    // 描述元更新在客體錄製、綁定前整批套用；沒有佇列（裝置尚未建立、已關閉）時常式直接交回原服務。
    if(allow_resident && lower=="vulkan-1.dll" && symbol=="vkUpdateDescriptorSets" && !x86_){
        static const bool enabled=[] {const auto* value=std::getenv("X64ARM_VULKAN_DESCRIPTOR_RING");return (!value || std::string_view(value)!="0") && !std::getenv("X64ARM_TRACE_VULKAN");}();
        if(enabled)if(const auto target=guest_thread_routine(symbol);target.value)return target;
    }
    if(lower=="ws2_32.dll" && (symbol=="htons" || symbol=="ntohs" || symbol=="htonl" || symbol=="ntohl")){
        static const bool enabled=[] {const auto* value=std::getenv("X64ARM_GUEST_WINSOCK_BYTEORDER");return !value || std::string_view(value)!="0";}();
        if(enabled){const auto target=guest_thread_routine(symbol.ends_with('s')?"WinsockSwap16":"WinsockSwap32");if(target.value)return target;}
    }
    const bool message_metadata=symbol=="GetMessageTime" || symbol=="GetMessagePos" || symbol=="GetMessageExtraInfo" || symbol=="SetMessageExtraInfo";
    if(lower=="user32.dll" && message_metadata){
        static const bool enabled=[] {const auto* v=std::getenv("X64ARM_GUEST_MESSAGE_METADATA");return !v || std::string_view(v)!="0";}();
        if(enabled){const auto target=guest_thread_routine(symbol);if(target.value)return target;}
    }
    if(lower=="user32.dll" && (symbol=="SwapMouseButton" || symbol=="GetDoubleClickTime" || symbol=="SetDoubleClickTime" || symbol=="GetCaretBlinkTime" || symbol=="SetCaretBlinkTime")){
        static const bool timing_routines=[] {const auto* value=std::getenv("X64ARM_GUEST_GUI_TIMING");return !value || std::string_view(value)!="0";}();
        if(timing_routines){const auto target=guest_thread_routine(symbol);if(target.value)return target;}
    }
    if(lower=="gdi32.dll" && (symbol=="GdiFlush" || symbol=="GdiGetBatchLimit" || symbol=="GdiSetBatchLimit")){
        static const bool batch_routines=[] {const auto* value=std::getenv("X64ARM_GUEST_GDI_BATCH");return !value || std::string_view(value)!="0";}();
        if(batch_routines){const auto target=guest_thread_routine(symbol);if(target.value)return target;}
    }
    // 舊版 CNG 匯入程式庫亦經 NCrypt provider 匯出 BCrypt 入口。
    if(lower=="ncrypt.dll" && symbol.starts_with("BCrypt"))lower="bcrypt.dll";
    static const bool interlocked_routines=[] {const auto* value=std::getenv("X64ARM_GUEST_INTERLOCKED");return !value || std::string_view(value)!="0";}();
    if (lower == "kernel32.dll"){
        if(guest_thread_routines_.value && runtime_.image.base && trace_services_.empty() && !startup_profile::enabled()){
            const auto entries=[](const auto& source) {
                std::unordered_map<std::string_view,std::size_t> table;
                for(const auto& routine:source)
                    if(!routine.symbol.starts_with("CM_") && !routine.symbol.starts_with("KeQuery") && !routine.symbol.starts_with("KeGet") && !routine.symbol.starts_with("Ndis") && routine.symbol!="ExIsProcessorFeaturePresent" && routine.symbol!="ExQueryPoolBlockSize" && !kernel_identity::routine(routine.symbol) && !nt_time_conversion(routine.symbol) && !routine.symbol.ends_with("SecurityAccessMask") && !routine.symbol.ends_with("SecurityDescriptorRMControl") && routine.symbol!="RtlCopySidAndAttributesArray" && security_thread_family(routine.symbol).empty() && !routine.symbol.starts_with("Alpc") && !prefix_table_routine(routine.symbol) && !generic_table_query(routine.symbol) && !kernel_bitmap_routine(routine.symbol) && routine.symbol!="_chkstk" && routine.symbol!="__chkstk" && !routine.symbol.ends_with("InterlockedCompareExchange64") && !routine.symbol.starts_with("ByteSwap") && !routine.symbol.starts_with("CrtInteger") &&
                       !routine.symbol.starts_with("_difftime") && !desktop_dpi_query(routine.symbol) && !detail::crt_startup_cell_offset(routine.symbol) && !routine.symbol.starts_with("vk"))table.try_emplace(routine.symbol,routine.entry);
                return table;
            };
            static const auto win32_routines=entries(detail::guest_thread_x86_routines);
            static const auto win64_routines=entries(detail::guest_thread_routines);
            // SRW 家族可獨立同成品對照（X64ARM_GUEST_SRW=0）；初始化只在字組沒有等待者位元時於客體完成，等待者／喚醒與錯誤仍沿原 provider。
            static const bool srw_routines=[] {const auto* value=std::getenv("X64ARM_GUEST_SRW");return !value || std::string_view(value)!="0";}();
            // 臨界區段家族同樣可獨立對照（X64ARM_GUEST_CS=0 回到原服務）。
            static const bool critical_routines=[] {const auto* value=std::getenv("X64ARM_GUEST_CS");return !value || std::string_view(value)!="0";}();
            // SList 家族（LOCK CMPXCHG16B）：常駐 AOT 已以 CASPAL 原生化 128 位元 CAS（X64ARM_AOT_PAIR_CAS），在 worker 上直接完成，
            // 不再經協調者（原本獨占映射鎖下序列化，每次往返 7～12 µs）。原生化前導向常式會不支援退出並全停單步（16.1→14.2 fps）。
            // X64ARM_GUEST_SLIST=0 回到協調者本地服務。
            static const bool slist_routines=[] {const auto* value=std::getenv("X64ARM_GUEST_SLIST");return !value || std::string_view(value)!="0";}();
            // 七個純量／指標 Interlocked API 留在客體原子指令路徑；不把自旋迴圈的每次 CAS 送回協調者。
            // 此開關僅供同一成品比對；SList 的獨立契約與開關保持原樣。
            static const bool language_routines=[] {const auto* value=std::getenv("X64ARM_GUEST_LANGUAGE_GROUPS");return !value || std::string_view(value)!="0";}();
            static const bool once_routines=[] {const auto* value=std::getenv("X64ARM_AOT_ONCE_LOWERING");return !value || std::string_view(value)!="0";}();
            const auto& routines=x86_?win32_routines:win64_routines;
            if(const auto found=routines.find(symbol);found!=routines.end() && (slist_routines || symbol.find("SList")==symbol.npos) &&
               (interlocked_routines || !symbol.starts_with("Interlocked") || symbol.find("SList")!=symbol.npos) &&
               (srw_routines || symbol.find("SRWLock")==symbol.npos) && (critical_routines || symbol.find("CriticalSection")==symbol.npos) &&
               (fls_mirror_ || !symbol.starts_with("FlsGetValue")) &&
               (once_routines || !symbol.starts_with("InitOnce")) &&
               !message_metadata && !symbol.starts_with("D3DXSH") && symbol!="SwapMouseButton" && symbol!="GetKeyboardType" && symbol!="OleBuildVersion" && !symbol.starts_with("RtlRun") && symbol!="SHAnsiToAnsi" && symbol!="SHUnicodeToUnicode" && !symbol.starts_with("SHGlobalCounter") && symbol!="CreateAllAccessSecurityAttributes" && symbol!="GetDoubleClickTime" && symbol!="SetDoubleClickTime" && symbol!="GetCaretBlinkTime" && symbol!="SetCaretBlinkTime" && !symbol.starts_with("Gdi") &&
               (language_routines || symbol!="IsValidLanguageGroup"))
                return GuestAddress{guest_thread_routines_.value+guest_thread_offset(found->second)};
        }
        // 程序堆積的 HeapAlloc／HeapFree：與 malloc／free 同頁共用配置區；X64ARM_GUEST_HEAPALLOC=0 回到原服務（同成品對照）。
        static const bool heap_routines=[] {const auto* value=std::getenv("X64ARM_GUEST_HEAPALLOC");return !value || std::string_view(value)!="0";}();
        if(heap_routines && !x86_ && guest_scalar_math_routines_.value && guest_heap_base_ && (symbol=="HeapAlloc" || symbol=="HeapFree"))
            for(const auto& routine:detail::guest_scalar_math_routines)if(routine.symbol==symbol)return GuestAddress{guest_scalar_math_routines_.value+routine.entry};
        // 核心服務與擴充 descriptor 相同：只索引不可變身分，保留首筆優先。
        static const auto core_index=[] {
            std::unordered_map<std::string_view,std::size_t> table;
            for(std::size_t i=0;i<services.size();++i)table.try_emplace(services[i].name,i);
            return table;
        }();
        if(const auto found=core_index.find(symbol);found!=core_index.end())
            return GuestAddress{stub_base_.value+found->second*16};
    }
    // D3DX9／10 的純數學匯出具有相同 ABI；限定已實作的數學服務，保留各版繪圖入口。
    if(lower=="d3dx10_43.dll")for(const auto& entry:math_service_descriptors())
        if(entry.family=="d3dx9_43.dll" && entry.symbol==symbol){lower="d3dx9_43.dll";break;}
    const auto family = crt_library(lower) ? "crt" : lower;
    if(const auto data=builtin_constant_address(lower,symbol);data.value)return data;
    if(lower=="msvcp100.dll" || lower=="msvcp140.dll" || lower=="msvcp120.dll")if(const auto data=msvcp100_data(symbol,lower!="msvcp100.dll",lower=="msvcp120.dll");data.value)return data;
    if(lower=="gdi32.dll" && (symbol=="pfnRealizePalette" || symbol=="pfnSelectPalette") && gdi_palette_hooks_[0])return GuestAddress{gdi_palette_hooks_[symbol=="pfnSelectPalette"?1:0]};
    if(lower=="msvcrt.dll"){
        if(symbol=="__pioinfo")return GuestAddress{runtime_.lowio_table};
        if(symbol=="__badioinfo")return GuestAddress{runtime_.bad_ioinfo};
    }
    if(lower=="msvcrt.dll" || legacy_crt_library(lower)){
        if(symbol=="_sys_errlist")return GuestAddress{runtime_.crt_errlist};
        if(symbol=="_sys_nerr")return GuestAddress{runtime_.crt_nerr_cell};
        if(symbol=="_pgmptr")return GuestAddress{runtime_base_.value+detail::crt_pgmptr_offset};
        if(symbol=="_wpgmptr")return GuestAddress{runtime_base_.value+detail::crt_wpgmptr_offset};
    }
    if(x86_ && lower=="msvcr80.dll" && symbol.starts_with("@_")){
        for(const auto& [name,entry]:vc8_heap_fastcalls)if(name==symbol){
            const auto base=crt_output_format::image_address(true);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(entry)};
        }
    }
    if(const auto* owner=crt_output_format::retry_provider(lower,symbol)){
        const auto base=crt_output_format::image_address(x86_);
        const auto image=runtime_.builtin_images.find(base);
        if(allow_resident && trace_services_.empty() && !startup_profile::enabled() && image!=runtime_.builtin_images.end())
            return GuestAddress{base+image->second.export_names.at(std::string(owner->prefix)+std::string(symbol))};
        return host_service_stub(lower,symbol);
    }
    if(symbol=="_amblksiz" || (allow_resident && trace_services_.empty() && !startup_profile::enabled())){
        if(const auto target=crt_output_format::amblksiz_entry(runtime_.builtin_images,x86_,lower,symbol);target.value)
            return target;
    }
    if (family == "crt") {
        // 舊 MSVCRT 與 UCRT 的 locale 前綴不同；共用物件管理與 NLS，保留各自的客體 ABI。
        if(lower=="msvcrt.dll" || lower.starts_with("msvcr")){
            if(symbol=="_create_locale" || symbol=="__create_locale")symbol="__x64arm_create_locale_legacy";
            else if(symbol=="_wcreate_locale")symbol="__x64arm_wcreate_locale_legacy";
            else if(symbol=="_get_current_locale" || symbol=="__get_current_locale")symbol="__x64arm_current_locale_legacy";
        }
        if(lower=="ucrtbase.dll" && symbol.starts_with("_o_") && !detail::ucrt_has_optional_export(symbol.substr(3),x86_)){
            if(required)throw std::invalid_argument("此 UCRT 架構沒有該私有轉送名稱");
            return GuestAddress{};
        }
        if(lower=="ucrtbase.dll" || lower=="api-ms-win-crt-math-l1-1-0.dll" || lower=="api-ms-win-crt-private-l1-1-0.dll"){
            if(const auto* entry=ucrt_float::find(symbol)){
                const auto base=msvcp_float::image_address(x86_);
                const auto image=runtime_.builtin_images.find(base);
                if(allow_resident && trace_services_.empty() && !startup_profile::enabled() && image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at(std::string(entry->routine))};
                return host_service_stub("ucrtbase.dll",entry->name);
            }

        }
        // UCRT 私有轉送入口保留原函式 ABI，直接共用已實作的公開服務。
        if ((lower=="api-ms-win-crt-private-l1-1-0.dll" || lower=="ucrtbase.dll") && symbol.starts_with("_o_")) {
            const auto target = symbol.substr(3);
            const auto function = crt_uchar_function(target);
            if (!function || *function == CrtMbrtoc16 || *function == CrtMbrtoc32) symbol = target;
        }
        if((lower=="api-ms-win-crt-conio-l1-1-0.dll" || lower=="api-ms-win-crt-private-l1-1-0.dll") &&
           (symbol=="__conio_common_vcscanf" || symbol=="__conio_common_vcwscanf"))lower="ucrtbase.dll";
        const bool uchar_api = crt_uchar_function(symbol).has_value();
        const bool versioned_mbc_api = crt_secure_set::lookup(symbol) || symbol == "_strerror_s" || symbol == "_mbsncat_s" || symbol == "_mbsncat_s_l";
        // VC12 以前的 L_tmpnam 只有 14 個字元。沿用舊 CRT 服務以保留目的緩衝區 ABI。
        if(legacy_crt_library(lower) && (symbol=="tmpnam" || symbol=="_wtmpnam" ||
           (secure_crt_library(lower) && (symbol=="tmpnam_s" || symbol=="_wtmpnam_s"))))lower="msvcrt.dll";
        // MSVCRT 的 C++ 配置入口共用程序 heap、釋放檢查與 new-handler 重試。
        if(symbol=="??2@YAPAXI@Z" || symbol=="??_U@YAPAXI@Z" || symbol=="??2@YAPEAX_K@Z" || symbol=="??_U@YAPEAX_K@Z")symbol="malloc";
        if(symbol=="??3@YAXPAX@Z" || symbol=="??_V@YAXPAX@Z" || symbol=="??3@YAXPEAX@Z" || symbol=="??_V@YAXPEAX@Z")symbol="free";
        // C++14 sized delete 仍使用同一個 heap；大小由配置器保存，cdecl 多餘參數由 caller 清理。
        if(symbol=="??3@YAXPAXI@Z" || symbol=="??_V@YAXPAXI@Z" || symbol=="??3@YAXPEAX_K@Z" || symbol=="??_V@YAXPEAX_K@Z")symbol="free";
        // 系統 msvcrt 的 x86 舊式匯出仍使用 32-bit time_t；UCRT 的無後綴入口使用 64-bit。
        symbol=crt_time_symbol(lower,symbol,x86_);
        symbol=crt_target(symbol);
        if(symbol=="_iob")return GuestAddress{runtime_base_.value+0x800};
        if(symbol=="_ctype")return GuestAddress{runtime_.ctype_table};
        if(symbol=="_mbctype")return GuestAddress{runtime_base_.value+CRT_MBC_PROCESS_TYPES};
        if(symbol=="_mbcasemap")return GuestAddress{runtime_base_.value+CRT_MBC_PROCESS_CASE};
        if(allow_resident && (!uchar_api || lower=="ucrtbase.dll") &&
           (!versioned_mbc_api || secure_crt_library(lower)) && trace_services_.empty() && !startup_profile::enabled()){
            const auto mbc=windows_address_layout::private_code_address(x86_?ExecutionMode::X86:ExecutionMode::X64,12);
            for(const auto base:{mbc,crt_complex::image_address(x86_),crt_search::image_address(x86_)}){
                if(base==mbc && symbol.starts_with("guest_"))continue;
                if(base!=mbc && symbol.starts_with("frame"))continue;
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    if(const auto entry=image->second.export_names.find(std::string(symbol));entry!=image->second.export_names.end())
                        return GuestAddress{base+entry->second};
            }
        }
        const std::array data{
            std::pair{"__argc", 0U}, std::pair{"__argv", 8U},
            std::pair{"__wargv", 56U}, std::pair{"__initenv", 112U},
            std::pair{"_environ", 16U}, std::pair{"__winitenv", 120U},
            std::pair{"_wenviron", 64U}, std::pair{"_fmode", 24U},
            std::pair{"_commode", 32U}, std::pair{"_acmdln", 48U}, std::pair{"_wcmdln", 104U},
            // 軟體 x87 除法不具有早期 Pentium FDIV 缺陷；保留 CRT 可寫資料 ABI。
            std::pair{"_adjust_fdiv", 72U}, std::pair{"_timezone",crt_time::timezone_offset},
            std::pair{"_daylight",crt_time::daylight_offset}, std::pair{"_tzname",crt_time::names_offset}, std::pair{"__mb_cur_max",128U}, std::pair{"_pctype",136U},
            // U+0000～U+00FF 的寬字元分類表（initialize_crt_wctype），與 __pwctype_func 指向同一份資料。
            std::pair{"_wctype",CRT_CTYPE_WIDE_ARRAY},
            // 舊版 CRT 資料（initialize_crt_wctype 建立）：_pwctype 指向 _wctype 表；_dstbias 與 __dstbias 同格。
            std::pair{"_pwctype",0x320U},std::pair{"_amblksiz",0x328U},std::pair{"_winver",0x330U},std::pair{"_winmajor",0x334U},
            std::pair{"_winminor",0x338U},std::pair{"_osver",0x33cU},std::pair{"_dstbias",crt_time::dstbias_offset}
        };
        for (const auto& [name, offset] : data) if (symbol == name) return GuestAddress{runtime_base_.value + offset};
    }
    // descriptor 與 stub 序號在程序期間固定；保留重複登錄時第一筆優先的語義。
    const auto& catalog=runtime_catalog();
    // DLL 明確登錄的版本 ABI 優先於 CRT 家族別名；例如 FH4 只屬於 vcruntime140_1。
    // 客體端常式只取代匯入位址；追蹤服務時維持宿主入口，讓每次呼叫仍可觀察。
    const auto routine=[&](std::size_t index){
        if(!allow_resident)return GuestAddress{stub_base_.value+(services.size()+index)*16};
        const auto& descriptor=catalog.table[index];
        if(!x86_ && descriptor.family=="ntdll.dll" && wow64_work_list::win64_routine(descriptor.symbol)){
            if(const auto entry=guest_thread_routine(descriptor.symbol);entry.value)return entry;
        }
        if((descriptor.family=="shcore.dll" || descriptor.family=="user32.dll") && desktop_dpi_query(descriptor.symbol)){
            if(const auto entry=guest_thread_routine(descriptor.symbol);entry.value)return entry;
        }
        if(descriptor.family=="apphelp.dll"){
            const auto base=apphelp_sdb_base(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                if(const auto entry=image->second.export_names.find(std::string(descriptor.symbol));entry!=image->second.export_names.end())
                    return GuestAddress{base+entry->second};
        }
        if(trace_services_.empty() && !startup_profile::enabled()){
            if(const auto* q=crt_ctype_tables::query(descriptor.symbol)){
                const auto* owner=crt_token::provider(descriptor.family=="crt"?"ucrtbase.dll":descriptor.family);
                const auto base=windows_address_layout::private_code_address(x86_?ExecutionMode::X86:ExecutionMode::X64,12);
                if(owner && crt_ctype_tables::owns(*owner)){
                    if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
                        const auto name="guest_"+std::string(q->routine)+std::to_string(owner->slot);
                        return GuestAddress{base+image->second.export_names.at(name)};
                    }
                }
            }
            if(descriptor.symbol=="rand" || descriptor.symbol=="srand"){
                static const bool diagnose=std::getenv("X64ARM_CRT_RANDOM_DIAGNOSTIC")!=nullptr;
                const auto* owner=crt_token::provider(descriptor.family=="crt"?"ucrtbase.dll":descriptor.family);
                const auto base=windows_address_layout::private_code_address(x86_?ExecutionMode::X86:ExecutionMode::X64,12);
                if(!diagnose && owner)if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
                    const auto name="guest_"+std::string(descriptor.symbol)+"_"+std::to_string(owner->slot);
                    return GuestAddress{base+image->second.export_names.at(name)};
                }
            }
            if(descriptor.symbol=="_dosmaperr"){
                const auto base=windows_address_layout::private_code_address(x86_?ExecutionMode::X86:ExecutionMode::X64,12);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at("guest_dosmaperr")};
            }
            if(!x86_ && descriptor.symbol=="__C_specific_handler"){
                const auto base=crt_search::image_address(false);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at("frameCSpecific")};
            }
            if(const auto target=crt_search::frame_target(descriptor.family,descriptor.symbol);!target.empty()){
                const auto base=crt_search::image_address(x86_);
                if(const auto img=runtime_.builtin_images.find(base);img!=runtime_.builtin_images.end())
                    return GuestAddress{base+img->second.export_names.at(target)};
            }
        }
        const bool win32_intrinsic=x86_ && (descriptor.symbol=="__control87_2" || crt_x87::arithmetic(descriptor.symbol) || crt_port_io::matches(descriptor.symbol));
        if((descriptor.family=="d2d1.dll" || win32_intrinsic) && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=msvcp_float::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
                const auto name=descriptor.symbol=="__control87_2"?"crt_control87_2":std::string(descriptor.symbol);
                if(const auto found=image->second.export_names.find(name);found!=image->second.export_names.end())
                    return GuestAddress{base+found->second};
            }
        }
        if(descriptor.family=="msvcp140_2.dll" && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=msvcp_float::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
                std::string entry="smf_";
                entry+=msvcp_smf::operation(descriptor.symbol);
                const auto found=image->second.export_names.find(entry);
                if(found!=image->second.export_names.end())return GuestAddress{base+found->second};
            }
        }
        if(descriptor.family=="crt" && trace_services_.empty() && !startup_profile::enabled()){
            if(const auto* transform=msvcp_legacy_mb::transform_routine(descriptor.symbol)){
                const auto base=msvcp_collate::image_address(x86_);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at(transform)};
            }
        }
        if(descriptor.symbol.find("tok")!=std::string_view::npos && trace_services_.empty() && !startup_profile::enabled()){
            const auto* token=crt_token::entry(descriptor.symbol);
            const auto* owner=crt_token::provider(descriptor.family=="crt"?"ucrtbase.dll":descriptor.family);
            if(token && owner && crt_token::supports(owner->version,*token)){
                const auto base=windows_address_layout::private_code_address(x86_?ExecutionMode::X86:ExecutionMode::X64,12);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at(crt_token::routine(*owner,*token))};
            }
        }
        if(legacy_decimal::conversion(descriptor.symbol) && trace_services_.empty() && !startup_profile::enabled()){
            if(const auto* owner=legacy_decimal::provider(descriptor.family)){
                const auto base=msvcp_numeric_dispatch::base_image_address(x86_);
                if(const auto im=runtime_.builtin_images.find(base);im!=runtime_.builtin_images.end()){
                    const auto name="sto"+std::string(owner->suffix)+(descriptor.symbol=="_Stof"?"f":"d");
                    if(const auto it=im->second.export_names.find(name);it!=im->second.export_names.end())
                        return GuestAddress{base+it->second};
                }
            }
        }
        if(x86_ && descriptor.family=="msvcrtd.dll" && trace_services_.empty() && !startup_profile::enabled()){
            if(descriptor.symbol=="strerror" || descriptor.symbol=="_strerror"){
                const auto base=windows_address_layout::private_code_address(ExecutionMode::X86,12);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                    return GuestAddress{base+image->second.export_names.at(descriptor.symbol=="strerror"?"guest_debug_strerror":"guest_debug_prefix_error")};
            }
            if(const auto entry=crt_output_format::debug_heap_entry(descriptor.symbol);!entry.empty()){
                const auto base=crt_output_format::image_address(true);
                if(const auto im=runtime_.builtin_images.find(base);im!=runtime_.builtin_images.end())
                    return GuestAddress{base+im->second.export_names.at(std::string(entry))};
            }
        }
        const auto allocation_name=descriptor.family=="msvcrtd.dll"?
            crt_output_format::debug_new_operation(descriptor.symbol):descriptor.symbol;
        if((crt_output_format::new_handler_service(allocation_name) || allocation_name==crt_output_format::new_handler_integer(x86_) ||
            (guest_scalar_math_routines_.value && (allocation_name=="malloc" || allocation_name=="_aligned_malloc"))) &&
           trace_services_.empty() && !startup_profile::enabled()){
            if(const auto* owner=crt_output_format::allocation_provider(descriptor.family)){
                const auto base=crt_output_format::image_address(x86_);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
                    const auto name=allocation_name==crt_output_format::new_handler_integer(x86_)?std::string_view{"clear_new_handler"}:allocation_name;
                    return GuestAddress{base+image->second.export_names.at(std::string(owner->prefix)+std::string(name))};
                }
            }
        }
        if((descriptor.symbol.ends_with("_output_format") || descriptor.symbol.find("printf")!=descriptor.symbol.npos) &&
           trace_services_.empty() && !startup_profile::enabled()){
            static const bool lower=[] {const auto* v=std::getenv("X64ARM_AOT_CRT_FORMAT_LOWERING");return !v || std::string_view(v)!="0";}();
            if(const auto* owner=crt_output_format::provider(descriptor.family);lower && owner){
                const auto base=crt_output_format::image_address(x86_);
                if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end()){
                    const auto target=std::string(owner->prefix)+std::string(descriptor.symbol);
                    if(const auto entry=image->second.export_names.find(target);entry!=image->second.export_names.end())
                        return GuestAddress{base+entry->second};
                }
            }
        }
        if(x86_ && descriptor.family=="crt" && (descriptor.symbol=="div" || descriptor.symbol=="lldiv")){
            if(const auto image=runtime_.builtin_images.find(rtl_integer_base);image!=runtime_.builtin_images.end())
                return GuestAddress{rtl_integer_base+image->second.export_names.at("guest_crt_"+std::string(descriptor.symbol))};
        }
        if(descriptor.family=="internal-rtl-integer" || (x86_ && descriptor.symbol=="_allmul")){
            if(const auto image=runtime_.builtin_images.find(rtl_integer_base);image!=runtime_.builtin_images.end()){
                const auto name="guest_"+std::string(descriptor.symbol);
                return GuestAddress{rtl_integer_base+image->second.export_names.at(name)};
            }
        }
        if(descriptor.family=="ntoskrnl.exe" && fsrtl_mcb::service(descriptor.symbol)
           && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=fsrtl_mcb::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                return GuestAddress{base+image->second.export_names.at(std::string(descriptor.symbol))};
        }
        if((descriptor.family=="ntoskrnl.exe" || descriptor.family=="ntdll.dll") && rtl_range::range_service(descriptor.symbol)
           && trace_services_.empty() && !startup_profile::enabled()){
            const auto base=rtl_range::image_address(x86_);
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                if(const auto entry=image->second.export_names.find(std::string(descriptor.symbol));entry!=image->second.export_names.end())
                    return GuestAddress{base+entry->second};
        }
        if(descriptor.family=="ntoskrnl.exe" &&
           (descriptor.symbol.starts_with("READ_REGISTER_") || descriptor.symbol.starts_with("WRITE_REGISTER_"))){
            if(const auto entry=guest_thread_routine(descriptor.symbol);entry.value)return entry;
        }
        if((descriptor.family=="netio.sys" || descriptor.family=="iphlpapi.dll") &&
           trace_services_.empty() && !startup_profile::enabled()){
            if(descriptor.symbol=="InitializeIpForwardEntry" || descriptor.symbol=="InitializeIpInterfaceEntry" || descriptor.symbol=="InitializeUnicastIpAddressEntry"){
                if(auto entry=ndis_buffers::lookup(runtime_.builtin_images,x86_,descriptor.symbol);entry.value)return entry;
            }
            if(descriptor.symbol.starts_with("ConvertInterfaceNameToLuid") || descriptor.symbol.starts_with("ConvertInterfaceLuidToName")){
                std::string routine=descriptor.family=="netio.sys"?"netio_":"iphlp_";
                routine+=descriptor.symbol;
                if(auto entry=ndis_buffers::lookup(runtime_.builtin_images,x86_,routine);entry.value)return entry;
            }
        }
        if(ndis_buffers::handles(descriptor.family,descriptor.symbol)){
            if(trace_services_.empty() && !startup_profile::enabled()){
                const auto entry=ndis_buffers::lookup(runtime_.builtin_images,x86_,descriptor.symbol);
                if(entry.value)return entry;
            }
            if(descriptor.family=="ndis.sys")if(const auto entry=guest_thread_routine(descriptor.symbol);entry.value)return entry;
        }
        if((descriptor.family=="cfgmgr32.dll" || descriptor.family=="setupapi.dll") &&
           (descriptor.symbol=="CM_Get_Version" || descriptor.symbol=="CM_Is_Version_Available") &&
           trace_services_.empty() && !startup_profile::enabled()){
            if(const auto entry=guest_thread_routine(descriptor.symbol);entry.value)return entry;
        }
        if((descriptor.family=="ntdll.dll" || descriptor.family=="ntoskrnl.exe") &&
           (descriptor.symbol=="RtlGetSuiteMask" || descriptor.symbol=="RtlGetNtProductType")){
            if(const auto entry=guest_thread_routine(descriptor.symbol);entry.value)return entry;
        }
        if(descriptor.family=="ntoskrnl.exe" && (descriptor.symbol=="ExVerifySuite" ||
           descriptor.symbol=="MmIsThisAnNtAsSystem" || descriptor.symbol=="IoIsWdmVersionAvailable" ||
           descriptor.symbol=="RtlIsNtDdiVersionAvailable" || descriptor.symbol=="RtlIsServicePackVersionInstalled" ||
           descriptor.symbol=="PsGetVersion")){
            if(const auto entry=guest_thread_routine(descriptor.symbol);entry.value)return entry;
        }
        if(descriptor.family=="ntdll.dll" && descriptor.symbol=="NtWow64IsProcessorFeaturePresent"){
            if(const auto entry=guest_thread_routine("ExIsProcessorFeaturePresent");entry.value)return entry;
        }
        if(descriptor.family=="ntoskrnl.exe" && (descriptor.symbol.starts_with("KeQuery") || descriptor.symbol.starts_with("KeGet") || descriptor.symbol=="ExIsProcessorFeaturePresent" || descriptor.symbol=="ExQueryPoolBlockSize" || kernel_identity::routine(descriptor.symbol))){
            if(const auto entry=guest_thread_routine(descriptor.symbol);entry.value)return entry;
        }
        if(descriptor.family==security_thread_family(descriptor.symbol) || (descriptor.family=="ntdll.dll" && (nt_time_conversion(descriptor.symbol) || descriptor.symbol=="RtlCopySidAndAttributesArray"))){
            if(const auto entry=guest_thread_routine(descriptor.symbol);entry.value)return entry;
        }
        if((descriptor.family=="advapi32.dll" && descriptor.symbol.ends_with("SecurityAccessMask")) ||
           ((descriptor.family=="advapi32.dll" || descriptor.family=="ntdll.dll") && descriptor.symbol.ends_with("SecurityDescriptorRMControl"))){
            if(const auto entry=guest_thread_routine(descriptor.symbol);entry.value)return entry;
        }
        if((descriptor.family=="ntdll.dll" || descriptor.family=="ntoskrnl.exe") && descriptor.symbol.starts_with("Alpc")){
            if(const auto entry=guest_thread_routine(descriptor.symbol);entry.value)return entry;
        }
        if(prefix_table_routine(descriptor.symbol)){
            static const bool enabled=[] {const auto* value=std::getenv("X64ARM_GUEST_PREFIX_TABLE");return !value || std::string_view(value)!="0";}();
            if(enabled)if(const auto entry=guest_thread_routine(descriptor.symbol);entry.value)return entry;
        }
        if(descriptor.family=="ntdll.dll" && generic_table_query(descriptor.symbol)){
            static const bool enabled=[] {const auto* value=std::getenv("X64ARM_GUEST_RTL_TABLE_QUERY");return !value || std::string_view(value)!="0";}();
            if(enabled)if(const auto entry=guest_thread_routine(descriptor.symbol);entry.value)return entry;
        }
        if(descriptor.family=="ntoskrnl.exe" && kernel_bitmap_routine(descriptor.symbol)){
            static const bool enabled=[] {const auto* value=std::getenv("X64ARM_GUEST_RTL_BITMAP");return !value || std::string_view(value)!="0";}();
            if(enabled)if(const auto entry=guest_thread_routine(descriptor.symbol);entry.value)return entry;
        }
        if(descriptor.family=="internal-stack-probe"){
            static const bool enabled=[] {const auto* value=std::getenv("X64ARM_GUEST_STACK_PROBE");return !value || std::string_view(value)!="0";}();
            if(enabled)if(const auto entry=guest_thread_routine(descriptor.symbol);entry.value)return entry;
        }
        if(interlocked_routines && descriptor.family=="internal-interlocked64"){
            // Win64 的兩個核心入口共用三個指標，第四個參數只屬於舊版自旋鎖 ABI。
            const auto entry=guest_thread_routine(x86_?descriptor.symbol:"ExfInterlockedCompareExchange64");
            if(entry.value)return entry;
        }
        if(descriptor.family=="internal-rtl-byteswap"){
            const auto target=guest_thread_routine(descriptor.symbol=="RtlUshortByteSwap"?"ByteSwapFast16":
                descriptor.symbol=="RtlUlongByteSwap"?"ByteSwapFast32":"ByteSwapFast64");
            if(target.value)return target;
        }
        if(descriptor.family=="crt"){
            if(descriptor.symbol.ends_with("errno")){
                if(const auto target=guest_thread_routine(descriptor.symbol);target.value)return target;
            }
            static constexpr std::pair<std::string_view,std::string_view> integer_routines[]{
#define CRT_INTEGER(name,routine,argc,wide) {#name,#routine},
#include "crt_rotate_absolute_entries.inc"
#undef CRT_INTEGER
            };
            static const bool crt_routines=[] {const auto* value=std::getenv("X64ARM_GUEST_CRT_ROUTINES");return !value || std::string_view(value)!="0";}();
            if(!x86_ && crt_routines)if(const auto name=resident_crt_routine(descriptor.symbol);!name.empty())
                if(const auto target=guest_thread_routine(name);target.value)return target;
            for(const auto& [name,entry]:integer_routines)if(name==descriptor.symbol){
                if(const auto target=guest_thread_routine(entry);target.value)return target;
                break;
            }
        }
        if(descriptor.family=="crt" && descriptor.symbol.starts_with("_byteswap_")){
            std::string_view name;
            if(descriptor.symbol=="_byteswap_ushort")name=x86_?"ByteSwapCrt16":"WinsockSwap16";
            else if(descriptor.symbol=="_byteswap_ulong")name=x86_?"ByteSwapCrt32":"WinsockSwap32";
            else if(descriptor.symbol=="_byteswap_uint64")name="ByteSwapCrt64";
            if(!name.empty())if(const auto target=guest_thread_routine(name);target.value)return target;
        }
        if(descriptor.family=="crtdll.dll"){
            const auto base=crtdll_text::image_address;
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                if(const auto entry=image->second.export_names.find(std::string(descriptor.symbol));
                   entry!=image->second.export_names.end())return GuestAddress{base+entry->second};
        }
        if(descriptor.family=="crt" && (descriptor.symbol=="difftime" || descriptor.symbol.starts_with("_difftime"))){
            const auto routine=descriptor.symbol=="difftime"?std::string_view{"_difftime64"}:descriptor.symbol;
            if(const auto entry=guest_thread_routine(routine);entry.value)return entry;
        }
        if(descriptor.family=="crt" && detail::crt_startup_cell_offset(descriptor.symbol)){
            if(const auto entry=guest_thread_routine(descriptor.symbol);entry.value)return entry;
        }
        if(descriptor.family=="crt" && descriptor.symbol=="_getdrive"){
            static const bool enabled=[] {const auto* v=std::getenv("X64ARM_GUEST_CRT_DIRECTORY");return !v || std::string_view(v)!="0";}();
            if(enabled){const auto entry=guest_thread_routine("CrtGetDrive");if(entry.value)return entry;}
        }
        // 使用既有執行緒常式的 resident AOT 路徑；停用 lowering／追蹤時保留完整 EH provider。
        if(descriptor.symbol=="__uncaught_exception" || descriptor.symbol=="?uncaught_exception@std@@YA_NXZ" ||
           descriptor.symbol=="__uncaught_exceptions" || descriptor.symbol=="?uncaught_exceptions@std@@YAHXZ"){
            static const bool enabled=[] {const auto* v=std::getenv("X64ARM_GUEST_CXX_EXCEPTION_STATE");return !v || std::string_view(v)!="0";}();
            if(enabled){const bool count=descriptor.symbol=="__uncaught_exceptions" || descriptor.symbol=="?uncaught_exceptions@std@@YAHXZ";
                const auto name=descriptor.family=="msvcp60.dll"?"CxxUncaughtVC6":(count?"CxxUncaughtCount":"CxxUncaughtAny");
                if(const auto entry=guest_thread_routine(name);entry.value)return entry;}
        }
        // 內建 time_get 虛擬表與匯出的基底實作同讀 facet；停用 lowering 時沿用宿主回呼。
        const bool time_get_base=(descriptor.family=="internal-msvcp120" || descriptor.family=="internal-msvcp140") &&
            (descriptor.symbol==(x86_?"DTimeGetDateOrder32":"DTimeGetDateOrder64") ||
             descriptor.symbol==(x86_?"WTimeGetDateOrder32":"WTimeGetDateOrder64"));
        const auto yarn=descriptor.family.starts_with("msvcp")?msvcp_yarn::resident_query(descriptor.symbol):std::string_view{};
        const auto* time_order=descriptor.family.starts_with("msvcp")?msvcp_time_get_order::binding(descriptor.symbol,x86_):nullptr;
        const auto locinfo_name=msvcp_locinfo_lifetime::resident(descriptor.family,descriptor.symbol,x86_);
        const auto vector=msvcp_locale_vectors::resident(descriptor.family,descriptor.symbol,x86_);
        const auto* string_entry=msvcp90_string::query_provider(descriptor.family)?msvcp90_string::query_binding(descriptor.symbol):nullptr;
        const auto legacy_routine=string_entry && descriptor.family!="msvcp90.dll"?
            msvcp90_string::native_name(*string_entry,descriptor.family):std::string{};
        const unsigned cursor_version=msvcp_detail::stream_version(descriptor.family);
        const auto* cursor_entry=cursor_version?msvcp_streambuf::binding(descriptor.symbol):nullptr;
        const auto* stream_member=msvcp_streambuf::member_binding(cursor_version,descriptor.symbol);
        const auto cursor_routine=cursor_entry?msvcp_streambuf::native_name(*cursor_entry,cursor_version):std::string{};
        std::string_view resident_name=descriptor.symbol;
        const auto* stringbuf=msvcp_stringbuf::find(descriptor.family,descriptor.symbol,x86_);
        if(stringbuf)resident_name=stringbuf->native;
        else if(stream_member)resident_name=stream_member->routine;
        else if(cursor_entry)resident_name=cursor_routine;
        else if(!legacy_routine.empty())resident_name=legacy_routine;
        else if(!vector.empty())resident_name=vector;
        else if(!locinfo_name.empty())resident_name=locinfo_name;
        else if(time_get_base)resident_name="guest_time_order_read5";
        else if(time_order)resident_name=msvcp_time_get_order::routine(*time_order,descriptor.family);
        else if(!yarn.empty())resident_name=yarn;
        const bool numeric=msvcp_numeric::provider(descriptor.family) &&
            (msvcp_numeric::function(descriptor.symbol) || msvcp_numeric::modern_function(descriptor.symbol));
        // locale 內部的字串操作一直保留在映像；公開入口仍依字串 lowering 設定選取。
        if((!string_entry || msvcp90_string::lowering_enabled()) &&
           (descriptor.family=="msvcp90.dll" || descriptor.family=="msvcp60.dll" || descriptor.family=="crt" || stringbuf || string_entry || cursor_entry || stream_member || numeric || !yarn.empty() || !locinfo_name.empty() || !vector.empty() || time_order || time_get_base ||
            (descriptor.family.starts_with("msvcp") && (msvcp_locale_ids::binding(descriptor.symbol,x86_) ||
             msvcp_timevec::binding(descriptor.symbol,x86_) || msvcp_container::member(descriptor.symbol,x86_) || msvcp_locinfo_words::binding(descriptor.symbol,x86_))) ||
            ((descriptor.family.starts_with("msvcp") || descriptor.family=="msvcm80.dll") && msvcp_locinfo_calendar::date_order(descriptor.symbol,x86_))) && trace_services_.empty()){
            const auto image=runtime_.builtin_images.find(msvcp90_string::image_address(x86_));
            if(image!=runtime_.builtin_images.end())if(const auto entry=image->second.export_names.find(std::string(resident_name));entry!=image->second.export_names.end())
                return GuestAddress{image->first+entry->second};
        }
        const auto guest_offset=[&]() -> std::uint64_t {
            if(descriptor.family=="mf.dll" || descriptor.family=="mfplat.dll" || descriptor.family=="evr.dll")return mf_image::image_offset;
            if(descriptor.family=="hid.dll")return hid_arrays_offset;
            if(descriptor.family=="winusb.dll" || descriptor.family=="usbd.sys")return usb_descriptors_offset;
            if(descriptor.family=="icu.dll")return icu_character_offset;
            return 0;
        }();
        if(guest_offset && trace_services_.empty()){
            const auto image=runtime_.builtin_images.find(callback_return_.value+guest_offset);
            if(image!=runtime_.builtin_images.end())if(const auto entry=image->second.export_names.find(std::string(descriptor.symbol));entry!=image->second.export_names.end())
                return GuestAddress{image->first+entry->second};
        }
        if(descriptor.family=="icu.dll" && trace_services_.empty() && !startup_profile::enabled()){
            const auto read_setting=[](const char* name){
                const auto* value=std::getenv(name);
                return !value || std::string_view(value)!="0";
            };
            static const bool trie=read_setting("X64ARM_GUEST_ICU_TRIE");
            static const bool string=read_setting("X64ARM_GUEST_ICU_STRING");
            static const bool text=read_setting("X64ARM_GUEST_ICU_TEXT");
            static const bool mapping=read_setting("X64ARM_GUEST_ICU_CASE");
            static const bool normalization=read_setting("X64ARM_GUEST_ICU_NORMALIZATION");
            static const bool enumeration=read_setting("X64ARM_GUEST_ICU_ENUMERATION");
            static const bool locale=read_setting("X64ARM_GUEST_ICU_LOCALE");
            static const bool currency=read_setting("X64ARM_GUEST_ICU_CURRENCY");
            static const bool calendar=read_setting("X64ARM_GUEST_ICU_CALENDAR");
            static const bool date_pattern=read_setting("X64ARM_GUEST_ICU_DATE_PATTERN");
            static const bool number=read_setting("X64ARM_GUEST_ICU_NUMBER");
            static const bool date_format=read_setting("X64ARM_GUEST_ICU_DATE_FORMAT");
            static const bool formatted=read_setting("X64ARM_GUEST_ICU_FORMATTED");
            static const bool bidi=read_setting("X64ARM_GUEST_ICU_BIDI");
            static const bool charset_detection=read_setting("X64ARM_GUEST_ICU_CHARSET_DETECTION");
            static const bool region=read_setting("X64ARM_GUEST_ICU_REGION");
            static const bool idna=read_setting("X64ARM_GUEST_ICU_IDNA");
            static const bool time_scale=read_setting("X64ARM_GUEST_ICU_TIME_SCALE");
            static const bool numbering_system=read_setting("X64ARM_GUEST_ICU_NUMBERING_SYSTEM");
            static const bool gender=read_setting("X64ARM_GUEST_ICU_GENDER");
            static const bool display_names=read_setting("X64ARM_GUEST_ICU_DISPLAY_NAMES");
            static const bool resources=read_setting("X64ARM_GUEST_ICU_RESOURCES");
            for(const auto base:{trie?icu_trie::image_address(x86_):0,string?icu_string::image_address(x86_):0,
                    text?icu_text::image_address(x86_):0,mapping?icu_case::image_address(x86_):0,
                    normalization?icu_normalization::image_address(x86_):0,
                    icu_converter_catalog::image_address(x86_),enumeration?icu_enumeration::image_address(x86_):0,locale?icu_locale::image_address(x86_):0,
                    currency?icu_currency::image_address(x86_):0,calendar?icu_calendar::image_address(x86_):0,
                    date_pattern?icu_date_pattern::image_address(x86_):0,number?icu_number::image_address(x86_):0,
                    date_format?icu_date_format::image_address(x86_):0,formatted?icu_formatted::image_address(x86_):0,
                    bidi?icu_bidi::image_address(x86_):0,
                    charset_detection?icu_charset_detection::image_address(x86_):0,
                    region?icu_region::image_address(x86_):0,idna?icu_idna::image_address(x86_):0,
                    time_scale?icu_time_scale::image_address(x86_):0,
                    numbering_system?icu_numbering_system::image_address(x86_):0,
                    gender?icu_gender::image_address(x86_):0,
                    display_names?icu_display_names::image_address(x86_):0,
                    resources?icu_resources::image_address(x86_):0}){
                if(!base)continue;
                const auto image=runtime_.builtin_images.find(base);
                if(image!=runtime_.builtin_images.end())
                    if(const auto entry=image->second.export_names.find(std::string(descriptor.symbol));entry!=image->second.export_names.end())
                        return GuestAddress{image->first+entry->second};
            }
        }
        if(descriptor.family=="user32.dll" && descriptor.symbol=="GetKeyboardType"){
            const auto entry=guest_thread_routine(descriptor.symbol);
            if(entry.value)return entry;
        }
        if(descriptor.family=="ole32.dll" && (descriptor.symbol=="OleBuildVersion" || descriptor.symbol=="CoBuildVersion")){
            const auto entry=guest_thread_routine("OleBuildVersion");
            if(entry.value)return entry;
        }
        if(descriptor.family=="vcomp140.dll"){
            const auto image=runtime_.builtin_images.find(callback_return_.value+vcomp_image_offset);
            if(image!=runtime_.builtin_images.end())if(const auto entry=image->second.export_names.find(std::string(descriptor.symbol));entry!=image->second.export_names.end())
                return GuestAddress{image->first+entry->second};
        }
        if(descriptor.family=="concrt140.dll"){
            const auto image=runtime_.builtin_images.find(callback_return_.value+concrt_queue::image_offset);
            if(image!=runtime_.builtin_images.end())if(const auto entry=image->second.export_names.find(std::string(descriptor.symbol));entry!=image->second.export_names.end())
                return GuestAddress{image->first+entry->second};
        }
        if((descriptor.family=="d3dx9_43.dll" && descriptor.symbol.starts_with("D3DX")) ||
           descriptor.family=="d3drm.dll" || descriptor.symbol=="D3DX10CheckVersion"){
            const auto image=runtime_.builtin_images.find(callback_return_.value+d3d9_formats::image_offset);
            if(image!=runtime_.builtin_images.end()){
                auto entry_name=std::string(descriptor.symbol);
                if(descriptor.symbol=="D3DX10CheckVersion")entry_name.append(descriptor.family.substr(7,2));
                if(const auto entry=image->second.export_names.find(entry_name);entry!=image->second.export_names.end())
                    return GuestAddress{image->first+entry->second};
            }
        }
        if(descriptor.family=="d3dx9_43.dll" && (descriptor.symbol=="D3DXSHAdd" ||
           descriptor.symbol=="D3DXSHScale" || descriptor.symbol=="D3DXSHDot")){
            const auto entry=guest_thread_routine(descriptor.symbol);
            if(entry.value)return entry;
        }
        if(descriptor.family=="shlwapi.dll" && (descriptor.symbol=="SHAnsiToAnsi" || descriptor.symbol=="SHUnicodeToUnicode")){
            const auto entry=guest_thread_routine(descriptor.symbol);
            if(entry.value)return entry;
        }
        if(descriptor.family=="shlwapi.dll" && descriptor.symbol=="#356"){
            const auto entry=guest_thread_routine("CreateAllAccessSecurityAttributes");
            if(entry.value)return entry;
        }
        if((descriptor.family=="shlwapi.dll" || descriptor.family=="internal-shell-counter") &&
            descriptor.symbol.starts_with("SHGlobalCounter") && trace_services_.empty()){
            static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_GUEST_SHELL_COUNTER");return !setting || std::string_view(setting)!="0";}();
            if(enabled){const auto entry=guest_thread_routine(descriptor.symbol);if(entry.value)return entry;}
        }
        if ((descriptor.family=="activeds.dll" || descriptor.family=="ntdsapi.dll") && trace_services_.empty()) {
            const auto image=runtime_.builtin_images.find(adsi_enumerator_base(x86_));
            const bool ansi_rdn=descriptor.symbol=="DsQuoteRdnValueA" || descriptor.symbol=="DsUnquoteRdnValueA";
            if (image!=runtime_.builtin_images.end() && (!ansi_rdn || (runtime_.image.base && process_ansi_is_utf8()))) {
                const auto entry=image->second.export_names.find(std::string(descriptor.symbol));
                if (entry!=image->second.export_names.end()) return GuestAddress{image->first+entry->second};
            }
        }
        if((descriptor.family=="internal-mapi-table" || descriptor.family=="internal-mapi-one" || descriptor.family=="internal-mapi-filetime" || descriptor.family=="internal-mapi-hex" || descriptor.family=="internal-mapi-property" || descriptor.family=="internal-mapi-reference" || descriptor.family=="internal-mapi-swap" || descriptor.family=="internal-mapi-nls" || descriptor.family=="internal-com-agile" || descriptor.family=="internal-atl-config" || descriptor.family=="internal-atl-metric" || descriptor.family=="internal-atl-devmode" || descriptor.family=="internal-atl-ax" || descriptor.family=="internal-atl-interface" || descriptor.family=="internal-atl-class" || descriptor.family=="internal-atl-window" || descriptor.family=="internal-atl-module" || descriptor.family=="internal-atl-connection" || (descriptor.family=="internal-shell-persist" && descriptor.symbol=="IUnknown_GetClassID") || descriptor.family=="internal-shell-owner" || descriptor.family=="internal-shell-identity" || descriptor.family=="internal-shell-slashes" ||
            descriptor.family=="internal-shell-dispatch" || descriptor.family=="internal-shell-fdsa" || descriptor.family=="internal-shell-map" || descriptor.family=="internal-shell-guid" || (descriptor.family=="ole32.dll" && descriptor.symbol=="CLSIDFromString") || descriptor.family=="internal-shell-extension" || descriptor.family=="internal-shell-field" || descriptor.family=="internal-shell-factory" || descriptor.family=="internal-shell-ole-string" ||
            (descriptor.family=="user32.dll" && (descriptor.symbol.starts_with("CharNext") || descriptor.symbol.starts_with("CharPrev") ||
                descriptor.symbol.starts_with("CharLower") || descriptor.symbol.starts_with("CharUpper") ||
                descriptor.symbol.starts_with("CharToOem") || descriptor.symbol.starts_with("OemToChar"))) ||
            (descriptor.family=="pathcch.dll" && (descriptor.symbol=="PathIsUNCEx" || descriptor.symbol.starts_with("PathCchAddBackslash") || descriptor.symbol.starts_with("PathCchRemoveBackslash") || descriptor.symbol=="PathCchRemoveFileSpec" || descriptor.symbol=="PathCchIsRoot" || descriptor.symbol=="PathCchSkipRoot" || descriptor.symbol=="PathCchStripToRoot")) ||
            (descriptor.family=="shlwapi.dll" && descriptor.symbol=="_SHGetInstanceExplorer") ||
            (descriptor.family=="shell32.dll" && (descriptor.symbol=="SHSetInstanceExplorer" || descriptor.symbol=="SHGetInstanceExplorer" || descriptor.symbol.starts_with("SheRemoveQuotes") || descriptor.symbol=="PathIsExe" ||
                descriptor.symbol=="ILGetNext" || descriptor.symbol=="ILGetSize" || descriptor.symbol=="ILFindLastID")) ||
            (descriptor.family=="shlwapi.dll" && (descriptor.symbol.ends_with("ExtensionA") || descriptor.symbol.ends_with("ExtensionW") || descriptor.symbol.starts_with("PathIsUNC") || descriptor.symbol.starts_with("PathIsRelative") ||
                descriptor.symbol.starts_with("PathParseIconLocation") || descriptor.symbol.starts_with("PathRemoveBlanks") ||
                descriptor.symbol.starts_with("PathCombine") || descriptor.symbol.starts_with("PathAppend") || descriptor.symbol.starts_with("PathRemoveFileSpec") || descriptor.symbol.starts_with("PathAddBackslash") || descriptor.symbol.starts_with("PathRemoveBackslash") || descriptor.symbol.starts_with("PathIsRoot") || descriptor.symbol.starts_with("PathStripToRoot") || descriptor.symbol.starts_with("PathSkipRoot") ||
                descriptor.symbol.starts_with("PathBuildRoot") || descriptor.symbol.starts_with("PathGetDriveNumber") || descriptor.symbol.starts_with("PathIsNetworkPath") ||
                descriptor.symbol.starts_with("PathFindFileName") || descriptor.symbol.starts_with("PathStripPath") ||
                descriptor.symbol.starts_with("PathGetArgs") || descriptor.symbol.starts_with("PathRemoveArgs") ||
                descriptor.symbol.starts_with("PathQuoteSpaces") || descriptor.symbol.starts_with("PathUnquoteSpaces") || descriptor.symbol.starts_with("StrCmp") ||
                descriptor.symbol=="ConnectToConnectionPoint" || descriptor.symbol=="IUnknown_GetWindow" || descriptor.symbol=="IUnknown_Set" || descriptor.symbol=="IUnknown_AtomicRelease" ||
                descriptor.symbol.starts_with("SHStripMneumonic") ||
                descriptor.symbol.starts_with("PathIsValidChar") || descriptor.symbol.starts_with("PathGetCharType")))) && trace_services_.empty()){
            const auto image=runtime_.builtin_images.find(callback_return_.value+com_agile::image_offset);
            if(image!=runtime_.builtin_images.end())if(const auto entry=image->second.export_names.find(std::string(descriptor.symbol=="_SHGetInstanceExplorer"?"SHGetInstanceExplorer":descriptor.symbol));entry!=image->second.export_names.end())
                return GuestAddress{image->first+entry->second};
        }
        if(guest_crt_algorithms_.base && trace_services_.empty() && (descriptor.family=="crt" || descriptor.family=="internal-crt-integer" ||
           descriptor.family=="msvcrtd.dll" ||
           descriptor.family=="vcomp140.dll" ||
           (descriptor.family=="advapi32.dll" && descriptor.symbol=="IsTextUnicode") ||
           (descriptor.family=="ntdll.dll" && descriptor.symbol=="RtlIsTextUnicode")))
            if(const auto found=guest_crt_algorithms_.export_names.find(std::string(descriptor.symbol));
               found!=guest_crt_algorithms_.export_names.end())
                return GuestAddress{guest_crt_algorithms_.base+found->second};
        if(guest_memory_routines_.value && trace_services_.empty())
            for(const auto& entry:guest_memory_routines)if(entry.family==descriptor.family && entry.symbol==descriptor.symbol)
                return GuestAddress{guest_memory_routines_.value+entry.entry};
        if(guest_scalar_math_routines_.value && trace_services_.empty() && descriptor.family=="crt" &&
           descriptor.symbol!="atoi" && (descriptor.symbol!="strtod" || guest_strtod_enabled()))
            for(const auto& entry:detail::guest_scalar_math_routines)if(entry.symbol==descriptor.symbol)
                return GuestAddress{guest_scalar_math_routines_.value+entry.entry};
        return GuestAddress{stub_base_.value+(services.size()+index)*16};
    };
    if(family=="crt" || (lower=="msvcrtd.dll" && std::ranges::find(crt_text_integer::debug_exports,symbol)!=std::end(crt_text_integer::debug_exports))){
        if(const auto entry=crt_text_integer::versioned(lower,symbol);!entry.empty())
            return routine(catalog.at("internal-crt-integer",entry));
    }
    if(lower!=family)if(const auto exact=catalog.find(lower,symbol);exact!=catalog.table.size())return routine(exact);
    if(const auto found=catalog.find(family,symbol);found!=catalog.table.size()){
        if(family=="crt")if(const auto* op=crt_search::termination_operation(symbol)){
            if(const auto* owner=crt_search::termination_owner(lower);owner && (x86_ || owner->bank<7))
                for(const auto& alias:crt_search::termination_operations)
                    if(alias.routine==op->routine && crt_search::exports_termination(*owner,alias))
                        return routine(catalog.at(owner->dll,alias.name));
        }
        return routine(found);
    }
    if(!required)return GuestAddress{};
    throw std::invalid_argument("未支援的 PE import：" + std::string(dll) + "!" + std::string(symbol));
}
// 名稱索引只保存不可變契約，不保存任何程序地址、架構或原生 provider 狀態。
const detail::BuiltinExportCatalog& detail::builtin_export_catalog(){
    // 固定描述元與別名的字串皆為常駐資料。僅為衍生名稱保留字串，追加時不移動先前的短字串。
    struct Catalog {
        std::deque<std::string> generated;
        BuiltinExportCatalog index;
    };
    static const auto names=[] {
        Catalog storage;
        auto& index=storage.index;
        const auto generated=[&](std::string value)->std::string_view{
            return storage.generated.emplace_back(std::move(value));
        };
        std::vector<std::string_view> all;
        all.reserve(std::size(services)+runtime_service_descriptors().size());
        for(const auto& service:services){index["kernel32.dll"].push_back(service.name);all.push_back(service.name);}
        for(const auto& service:runtime_service_descriptors()){
            index[service.family].push_back(service.symbol);all.push_back(service.symbol);
            if(service.family=="ntdll.dll" && service.symbol.starts_with("Nt"))
                index[service.family].push_back(generated("Zw"+std::string(service.symbol.substr(2))));
            if(service.family=="bcrypt.dll" && service.symbol.starts_with("BCrypt"))index["ncrypt.dll"].push_back(service.symbol);
        }
        // 別名不必另有同名 descriptor；依共用目錄列舉後，由 resolve_service 核對實際目標。
        for(const auto& alias:detail::service_export_aliases)index[alias.family].push_back(alias.symbol);
        for(const auto& entry:vc8_heap_fastcalls)index["msvcr80.dll"].push_back(entry.first);
        for(const auto& module:msvcp_lockit::modules)if(!module.managed && module.version<=110){
            for(const auto& entry:msvcp_collate::entries)for(bool win32:{true,false})
                if(entry.supports(module.version,win32))index[module.name].push_back(entry.name(win32));
            for(const auto& entry:msvcp_messages::entries)for(bool win32:{true,false})
                if(entry.supports(module.version,win32))index[module.name].push_back(entry.name(win32));
            for(const auto& entry:msvcp_numeric_lifetime::entries)for(bool win32:{true,false})
                if(msvcp_numeric_lifetime::supports(entry,module.version,win32))index[module.name].push_back(entry.symbol(win32));
        }
        for(auto dll:msvcp_time_lifetime::families)for(auto symbol:msvcp_facet_tables::own_tables(dll))index[dll].push_back(symbol);
        for(const auto& module:msvcp_lockit::modules)
          for(const auto members:{std::span<const msvcp_numpunct::Entry>{msvcp_numpunct::entries},std::span<const msvcp_numpunct::Entry>{msvcp_numpunct::money_entries}})
          for(const auto& entry:members){
            if(msvcp_numpunct::supports(module,entry,true))index[module.name].push_back(entry.x86);
            if(msvcp_numpunct::supports(module,entry,false))index[module.name].push_back(entry.x64);
        }
        for(const auto& module:msvcp_lockit::modules)if(!module.managed){
            const auto add_fields=[&](const auto& fields){
                for(const auto& field:fields){
                    if(msvcp_num_get::supports(field,module.version,true))index[module.name].push_back(field.name.x86);
                    if(msvcp_num_get::supports(field,module.version,false))index[module.name].push_back(field.name.x64);
                }
            };
            add_fields(msvcp_num_get::integer_fields);
            add_fields(msvcp_num_get::float_fields);
        }
        for(const auto& module:msvcp_lockit::modules)for(const auto& entry:msvcp_num_get::hex_digits(module.name)){
            index[module.name].push_back(entry.name.x86);
            index[module.name].push_back(entry.name.x64);
        }
        for(const auto& module:msvcp_lockit::modules)for(const auto& entry:msvcp_num_put_output::entries){
            if(msvcp_num_put_output::supports(module,entry,true))index[module.name].push_back(entry.x86);
            if(msvcp_num_put_output::supports(module,entry,false))index[module.name].push_back(entry.x64);
        }
        for(const auto& module:msvcp_lockit::modules)for(const auto& entry:msvcp_time_get_fields::entries){
            if(msvcp_time_get_fields::supports(module,entry,true))index[module.name].push_back(entry.x86);
            if(msvcp_time_get_fields::supports(module,entry,false))index[module.name].push_back(entry.x64);
        }
        for(const auto& module:msvcp_lockit::modules)for(const auto& entry:msvcp_numeric_dispatch::money_entries){
            if(msvcp_numeric_dispatch::supports(module,entry,true))index[module.name].push_back(entry.x86);
            if(msvcp_numeric_dispatch::supports(module,entry,false))index[module.name].push_back(entry.x64);
        }
        for(const auto& module:msvcp_lockit::modules)for(const auto& entry:msvcp_numeric_dispatch::entries){
            if(msvcp_numeric_dispatch::supports(module,entry,true))index[module.name].push_back(entry.x86);
            if(msvcp_numeric_dispatch::supports(module,entry,false))index[module.name].push_back(entry.x64);
            if(msvcp_numeric_dispatch::base_supports(module,entry,true))index[module.name].push_back(entry.base_x86);
            if(msvcp_numeric_dispatch::base_supports(module,entry,false))index[module.name].push_back(entry.base_x64);
        }
        for(const auto& module:msvcp_lockit::modules)for(const auto& entry:msvcp_num_put_formats::entries){
            if(msvcp_num_put_formats::supports(module,entry,true))index[module.name].push_back(entry.x86);
            if(msvcp_num_put_formats::supports(module,entry,false))index[module.name].push_back(entry.x64);
        }
        for(const auto& module:msvcp_lockit::modules)for(const auto& entry:msvcp_ctype::entries){
            if(msvcp_ctype::supports(module,entry,true))index[module.name].push_back(entry.win32);
            if(msvcp_ctype::supports(module,entry,false))index[module.name].push_back(entry.win64);
        }
        for(const auto& module:msvcp_lockit::modules)if(module.managed){
            for(const auto name:msvcp_streamsize_manip::flag_names)index[module.name].push_back(name);
            for(const auto name:msvcp_streamsize_manip::int_names)index[module.name].push_back(name);
            for(const auto name:msvcp_streamsize_manip::long_names)index[module.name].push_back(name);
        }
        for(const auto& module:msvcp_lockit::modules)for(const auto& entry:msvcp_lockit::entries){
            if(msvcp_lockit::supports(module,entry,true))index[module.name].push_back(entry.win32);
            if(msvcp_lockit::supports(module,entry,false))index[module.name].push_back(entry.win64);
        }
        for(const auto family:d3dx_guest_families)for(const auto symbol:d3dx_guest_exports)
            if(d3dx_guest_export(family,symbol))index[family].push_back(symbol);
        for(const auto& symbol:index["dbghelp.dll"])
            if(detail::builtin_provider_export_family("imagehlp.dll",symbol)=="dbghelp.dll")index["imagehlp.dll"].push_back(symbol);
        for(auto& [module,symbols]:index){
            const auto table=detail::builtin_numbered_exports(module);
            for(std::size_t ordinal=1;ordinal<table.size();++ordinal)
                if(!table[ordinal].empty())symbols.push_back(generated("#"+std::to_string(ordinal)));
        }
        for(const auto& [ordinal,name]:detail::ole_ordinal_exports){(void)name;index["oleaut32.dll"].push_back(generated("#"+std::to_string(ordinal)));}
        for(const auto& provider:concrt_timer::providers)for(const auto& entry:concrt_timer::methods)
            if(concrt_timer::supports(entry,provider)){
                index[provider.dll].push_back(entry.win32);index[provider.dll].push_back(entry.win64);
            }
        for(const auto module:concrt_resource::providers){
            index[module].push_back(concrt_helpers::yield);
            if(concrt_helpers::supports_context_wrapper(module))index[module].push_back(concrt_helpers::oversubscribe);
            for(const auto& member:concrt_helpers::resident_members)if(member.supports(module)){
                index[module].push_back(member.win32);index[module].push_back(member.win64);
            }
            for(const auto& entry:concrt_helpers::assignments)if(!entry.move || module=="concrt140.dll"){
                index[module].push_back(entry.win32);index[module].push_back(entry.win64);
            }
            for(const auto& e:concrt_resource::entries){
                index[module].push_back(e.win32);index[module].push_back(e.win64);
            }
        }
        for(const auto& provider:concrt_exception::providers)for(const auto& type:concrt_exception::classes)
            if(type.versions&provider.version)for(bool win32:{false,true})for(bool message:{false,true})
                index[provider.dll].push_back(type.name(win32,message));
        for(const auto* module:{"msvcr100.dll","msvcr110.dll","msvcr120.dll","msvcp100.dll","msvcp110.dll","msvcp120.dll"})
            for(const auto& symbol:index["concrt140.dll"])if(detail::builtin_provider_export_family(module,symbol)=="concrt140.dll")index[module].push_back(symbol);
        for(const auto& service:math_service_descriptors())if(service.family=="d3dx9_43.dll")index["d3dx10_43.dll"].push_back(service.symbol);
        std::ranges::sort(all);
        // CRT 別名仍經 resolve_service 選擇版本及 x86 ABI；只加入既有可列舉名稱。
        for(const auto symbol:{"_create_locale","__create_locale","_wcreate_locale","_get_current_locale","__get_current_locale",
            "??2@YAPAXI@Z","??_U@YAPAXI@Z","??2@YAPEAX_K@Z","??_U@YAPEAX_K@Z",
            "??3@YAXPAX@Z","??_V@YAXPAX@Z","??3@YAXPEAX@Z","??_V@YAXPEAX@Z",
            "??3@YAXPAXI@Z","??_V@YAXPAXI@Z","??3@YAXPEAX_K@Z","??_V@YAXPEAX_K@Z"})
            if(std::ranges::binary_search(all,std::string_view{symbol}))index["crt"].push_back(symbol);
        for(const auto& [alias,target]:detail::crt_export_aliases)
            if(std::ranges::binary_search(all,target))index["crt"].push_back(alias);
        for(const auto symbol:all)if(symbol.starts_with("_o_"))index["api-ms-win-crt-private-l1-1-0.dll"].push_back(symbol);
        // Windows ucrtbase 實際匯出的 _o_ 名稱；目標函式未實作者在下方解析失敗而不發布。
        for(const auto name:detail::ucrt_optional_exports){const auto symbol=generated("_o_"+std::string(name));index["ucrtbase.dll"].push_back(symbol);index["api-ms-win-crt-private-l1-1-0.dll"].push_back(symbol);}
        auto& legacy=index["wsock32.dll"];
        const auto& winsock=index["ws2_32.dll"];
        legacy.insert(legacy.end(),winsock.begin(),winsock.end());
        // 各來源都加入後一次排序去重，PE 匯出順序及大小寫比較與原有集合一致。
        for(auto& [family,symbols]:index){
            std::ranges::sort(symbols);
            symbols.erase(std::unique(symbols.begin(),symbols.end()),symbols.end());
            symbols.shrink_to_fit();
        }
        return storage;
    }();
    return names.index;
}
std::map<std::string,std::uint64_t> WindowsServices::builtin_export_targets(std::string_view family) const {
    family=detail::builtin_module_redirect(family);
    startup_profile::Scope measurement("builtin_exports",family,true);
    const auto& names=detail::builtin_export_catalog();
    std::map<std::string,std::uint64_t> result;
    const auto guest_entry=[&](GuestAddress target){
        if(target.value==runtime_.cxx_exceptions.image.entry ||
           concrt_exception::constructor_address(runtime_.cxx_exceptions.image.base,target.value))return true;
        // 與 resolve_service 共用架構對應的執行緒函式目錄，包含直接返回與同步原語。
        if(guest_thread_routines_.value){
            const auto contains=[&](const auto& routines){
                return std::any_of(routines.begin(),routines.end(),[&](const auto& entry){
                    return target.value==guest_thread_routines_.value+guest_thread_offset(entry.entry);
                });
            };
            if(x86_?contains(detail::guest_thread_x86_routines):contains(detail::guest_thread_routines))return true;
        }
        if(guest_memory_routines_.value)
            for(const auto& entry:guest_memory_routines)if(target.value==guest_memory_routines_.value+entry.entry)return true;
        if(guest_scalar_math_routines_.value)
            for(const auto& entry:detail::guest_scalar_math_routines)if(target.value==guest_scalar_math_routines_.value+entry.entry)return true;
        if(guest_crt_algorithms_.base)
            for(const auto& [name,entry]:guest_crt_algorithms_.export_names){
                (void)name;if(target.value==guest_crt_algorithms_.base+entry)return true;
            }
        const auto d3d9_base=callback_return_.value+d3d9_formats::image_offset;
        if(target.value>=d3d9_base && target.value-d3d9_base<0x10000){
            const auto image=runtime_.builtin_images.find(d3d9_base);
            if(image!=runtime_.builtin_images.end())for(const auto& [name,rva]:image->second.export_names)
                if((name.starts_with("D3DX") || name.starts_with("D3DRM")) && target.value==d3d9_base+rva)return true;
        }
        if(const auto image=runtime_.builtin_images.find(msvcp90_string::image_address(x86_));image!=runtime_.builtin_images.end())
            for(const auto& [name,entry]:image->second.export_names){(void)name;if(target.value==image->first+entry)return true;}
        if(const auto image=runtime_.builtin_images.find(callback_return_.value+com_agile::image_offset);image!=runtime_.builtin_images.end())
            for(const auto& [name,entry]:image->second.export_names){(void)name;if(target.value==image->first+entry)return true;}
        if(const auto image=runtime_.builtin_images.find(callback_return_.value+mf_image::image_offset);image!=runtime_.builtin_images.end())
            for(const auto& [name,entry]:image->second.export_names){(void)name;if(target.value==image->first+entry)return true;}
        if(const auto image=runtime_.builtin_images.find(apphelp_sdb_base(x86_));image!=runtime_.builtin_images.end())
            for(const auto& [name,entry]:image->second.export_names){(void)name;if(target.value==image->first+entry)return true;}
        for(const auto base:{adsi_enumerator_base(x86_),msvcp_float::image_address(x86_),msvcp_collate::image_address(x86_),msvcp_numeric_lifetime::money_image_address(x86_),msvcp_numeric_lifetime::image_address(x86_),msvcp_iostream::image_address(x86_),msvcp_filebuf::stream_image_address(x86_),msvcp_classic::image_address(x86_),propsys_scalar_base(x86_),propsys_bag_base(x86_),propsys_memstore_base(x86_),msvcp_numeric_dispatch::base_image_address(x86_),msvcp_numeric_dispatch::image_address(x86_),msvcp_lockit::image_address(x86_),callback_return_.value+comctl_array_offset,callback_return_.value+hid_arrays_offset,callback_return_.value+usb_descriptors_offset,
                bluetooth_sdp_base(x86_),callback_return_.value+icu_character_offset,icu_trie::image_address(x86_),icu_string::image_address(x86_),
                icu_text::image_address(x86_),icu_case::image_address(x86_),icu_normalization::image_address(x86_),
                icu_converter_catalog::image_address(x86_),icu_enumeration::image_address(x86_),icu_locale::image_address(x86_),icu_currency::image_address(x86_),
                icu_calendar::image_address(x86_),icu_date_pattern::image_address(x86_),icu_number::image_address(x86_),
                icu_date_format::image_address(x86_),icu_formatted::image_address(x86_),icu_bidi::image_address(x86_),
                icu_charset_detection::image_address(x86_),
                icu_region::image_address(x86_),
                icu_idna::image_address(x86_),
                icu_time_scale::image_address(x86_),
                icu_numbering_system::image_address(x86_),
                icu_gender::image_address(x86_),
                icu_display_names::image_address(x86_),
                icu_resources::image_address(x86_),
                windows_address_layout::private_code_address(x86_?ExecutionMode::X86:ExecutionMode::X64,12),
                crt_complex::image_address(x86_),crt_search::image_address(x86_),crt_output_format::image_address(x86_),shell_scan::image_address(x86_),
                x86_?crtdll_text::image_address:0,x86_?rtl_integer_base:0})
            if(const auto image=runtime_.builtin_images.find(base);image!=runtime_.builtin_images.end())
                for(const auto& [name,entry]:image->second.export_names){(void)name;if(target.value==image->first+entry)return true;}
        if(const auto image=runtime_.builtin_images.find(callback_return_.value+vcomp_image_offset);image!=runtime_.builtin_images.end())
            for(const auto& [name,entry]:image->second.export_names){(void)name;if(target.value==image->first+entry)return true;}
        if(const auto image=runtime_.builtin_images.find(callback_return_.value+d3dx_thread_pump_offset);image!=runtime_.builtin_images.end())
            for(const auto& [name,entry]:image->second.export_names){(void)name;if(target.value==image->first+entry)return true;}
        if(const auto image=runtime_.builtin_images.find(callback_return_.value+xaudio_lowering::image_offset);image!=runtime_.builtin_images.end())
            for(const auto& [name,entry]:image->second.export_names){(void)name;if(target.value==image->first+entry)return true;}
        if(const auto image=runtime_.builtin_images.find(callback_return_.value+concrt_queue::image_offset);image!=runtime_.builtin_images.end())
            for(const auto& [name,entry]:image->second.export_names){(void)name;if(target.value==image->first+entry)return true;}
        return false;
    };
    const auto add_family=[&](std::string_view name){
        const auto found=names.find(name);if(found==names.end())return;
        for(const auto& symbol:found->second){
            if(x86_ && (symbol=="KiUserExceptionDispatcher" || symbol=="KiUserApcDispatcher"))continue; // 本入口目前實作 x64 的核心堆疊 ABI。
            const auto target=resolve_service(family,symbol,false);
            // 客體函式仍是同一個 CRT 匯出；只有精確入口可發布，不把資料槽當成函式。
            if(target.value && (handles(target) || guest_entry(target)))result.try_emplace(std::string(symbol),target.value);
        }
    };
    const auto provider=detail::builtin_provider_family(windows_api_set_host(family));
    add_family(provider);
    if(provider!=family)add_family(family);
    if(crt_library(family))add_family("crt");
    return result;
}
GuestAddress WindowsServices::bind_import(std::string_view dll, std::string_view symbol, bool trap_unresolved) {
    try { return resolve(dll, symbol); }
    catch (const std::invalid_argument&) { if (!trap_unresolved) throw; }
    const auto key = std::string(dll) + "!" + std::string(symbol);
    auto found = std::find(unresolved_imports_.begin(), unresolved_imports_.end(), key);
    if (found == unresolved_imports_.end()) {
        if (unresolved_imports_.size() >= 4096) throw std::invalid_argument("未解析 import 超過上限");
        unresolved_imports_.push_back(key); found = std::prev(unresolved_imports_.end());
    }
    return GuestAddress{unresolved_base_.value + static_cast<std::uint64_t>(found - unresolved_imports_.begin()) * 16};
}
void WindowsServices::complete_call(GuestState& state, GuestMemory& memory, std::uint64_t value) {
    if (!x86_) { WindowsCall(state,memory,0).return_to(state,value);return; }
    if (!stock_gui_class(state.rip.value).empty()) { WindowsCall(state,memory,4).return_to(state,value);return; }
    if (state.rip.value >= stub_base_.value && (state.rip.value-stub_base_.value)%16 == 0) {
        const auto index=(state.rip.value-stub_base_.value)/16;
        if(index<services.size()){WindowsCall(state,memory,services[index].arguments,true,services[index].wide_arguments).return_to(state,value);return;}
        const auto extended=runtime_service_descriptors();
        if(index-services.size()<extended.size()){WindowsCall(state,memory,extended[index-services.size()]).return_to(state,value);return;}
    }
    throw HostCallFault("Win32 非同步呼叫缺少原始 API 入口，無法決定堆疊清理量");
}
void WindowsServices::install_guard(GuestMemory& memory, const RuntimeImage& image) {
    if(!image.guard_cf)return;
    // GetProcessMitigationPolicy 的 EnableXfg 維持關閉；所有相容入口仍做實際 CFG 檢查。
    // 已驗證目標走客體快速路徑；追蹤或未啟用時保留完整服務 stub。
    const auto check=guard_fast_code_.value?guard_fast_code_.value:callback_return_.value+0x60;
    const auto dispatch=guard_fast_code_.value && !x86_?guard_fast_code_.value+0x40:callback_return_.value+0x70;
    for(const auto& [cell,target]:std::array<std::pair<std::uint64_t,std::uint64_t>,5>{{{image.guard_check_cell,check},{image.guard_dispatch_cell,dispatch},{image.guard_xfg_check_cell,check},{image.guard_xfg_dispatch_cell,dispatch},{image.guard_xfg_table_dispatch_cell,dispatch}}}){
        if(!cell)continue;const unsigned unit=x86_?4U:8U;std::array<std::uint8_t,8> data{};for(unsigned n=0;n<unit;++n)data[n]=static_cast<std::uint8_t>(target>>(n*8));
        // 與 IAT 一樣只在新映像初始化期間寫入；保留唯讀頁的穩定性，
        // 同頁其他 loader patch 仍可完成，客體不能改寫 CFG 入口。
        memory.initialize_readonly(GuestAddress{cell},std::span(data).first(unit));
    }
}
bool WindowsServices::guard_target(const GuestMemory& memory,std::uint64_t target) const {
    if(target>=stub_base_.value && target-stub_base_.value<(services.size()+runtime_service_descriptors().size())*16 && (target-stub_base_.value)%16==0)return true;
    if(!stock_gui_class(target).empty())return true;
    const auto mapping=memory.query(GuestAddress{target});if(!mapping || !(mapping->permissions&permission(Access::Execute)))return false;
    const auto* image=module_image(target,true);if(!image || !image->guard_cf)return true;
    const auto rva=static_cast<std::uint32_t>(target-image->base);
    const auto first=std::lower_bound(image->guard_targets.begin(),image->guard_targets.end(),rva&~15U);
    for(auto at=first;at!=image->guard_targets.end() && (*at&~15U)==(rva&~15U);++at)if(*at==rva || (*at&15U))return true;
    return false;
}
void WindowsServices::remember_guard_target(GuestMemory& memory,std::uint64_t target) noexcept {
    if(!guard_fast_table_.value)return;
    std::array<std::uint8_t,8> bytes{};for(unsigned n=0;n<8;++n)bytes[n]=static_cast<std::uint8_t>(target>>(8*n));
    try{
        if(guard_two_way()){
            // 新目標放在第一槽，原第一槽移到第二槽；兩槽都只放已驗證的目標，中途被讀到也只是較舊的有效內容。
            const auto set=guard_fast_table_.value+(guard_table_index(target)&~std::size_t{1})*8;
            const auto first=memory.load(GuestAddress{set},64);
            if(first==target || memory.load(GuestAddress{set+8},64)==target)return;
            std::array<std::uint8_t,8> moved{};for(unsigned n=0;n<8;++n)moved[n]=static_cast<std::uint8_t>(first>>(8*n));
            memory.write(GuestAddress{set+8},moved);memory.write(GuestAddress{set},bytes);
        }else memory.write(GuestAddress{guard_fast_table_.value+guard_table_index(target)*8},bytes);
    }catch(const std::exception&){}
}
std::uint64_t WindowsServices::guard_table_generation_key(const GuestMemory& memory) const noexcept {return guard_table_key(memory);}
void WindowsServices::refresh_guard_table(GuestMemory& memory) noexcept {
    // 已驗證目標可能已失效：在客體恢復執行前整表清空，之後由完整檢查重新填入。
    if(!guard_fast_table_.value || guard_table_generation_==guard_table_key(memory))return;
    guard_table_generation_=guard_table_key(memory);++guard_statistics.flushes;
    static const std::vector<std::uint8_t> empty(guard_table_bytes,0xff);
    try{memory.write(guard_fast_table_,empty);}catch(const std::exception&){}
}
bool WindowsServices::handles(GuestAddress address) const noexcept {
    // 所有服務與 callback 入口都位於這個保留地址區，且以 16 bytes 對齊。
    // 一般客體程式碼不必呼叫控制項查詢或取得完整 API 表。
    if (address.value < unresolved_base_.value || (address.value & 15U)) return false;
    if(!stock_gui_class(address.value).empty())return true;
    if (address.value >= unresolved_base_.value && address.value - unresolved_base_.value < unresolved_imports_.size() * 16 &&
        (address.value - unresolved_base_.value) % 16 == 0) return true;
    if(address.value==callback_return_.value+0xe0 || address.value==callback_return_.value+0x60 || address.value==callback_return_.value+0x70)return true;
    if(!x86_ && address.value==callback_return_.value+detail::vectored_fast::return_offset)return true;
    if(!x86_ && address.value==callback_return_.value+detail::seh_fast::return_offset)return true;
    return address.value == callback_return_.value+0xa0 || address.value == callback_return_.value+0x80 || address == thread_start_ || address == thread_return_ || address == process_exit_retry_ || address == callback_return_ || address == startup_entry_ || address == exception_entry_ || (address.value >= stub_base_.value && address.value - stub_base_.value < (services.size() + runtime_service_descriptors().size()) * 16 &&
        (address.value - stub_base_.value) % 16 == 0);
}
GuestAddress WindowsServices::guest_thread_routine(std::string_view symbol) const noexcept {
    if(!guest_thread_routines_.value || !runtime_.image.base || !trace_services_.empty() || startup_profile::enabled())return GuestAddress{0};
    if(x86_){for(const auto& routine:detail::guest_thread_x86_routines)if(routine.symbol==symbol)return GuestAddress{guest_thread_routines_.value+guest_thread_offset(routine.entry)};}
    else for(const auto& routine:detail::guest_thread_routines)
        if(routine.symbol==symbol)
            return GuestAddress{guest_thread_routines_.value+guest_thread_offset(routine.entry)};
    return GuestAddress{0};
}
std::string_view WindowsServices::name(GuestAddress address) const noexcept {
    if(!stock_gui_class(address.value).empty())return "Windows 控制項 WNDPROC";
    if (address.value >= unresolved_base_.value && address.value - unresolved_base_.value < unresolved_imports_.size() * 16 &&
        (address.value - unresolved_base_.value) % 16 == 0) return unresolved_imports_[(address.value - unresolved_base_.value) / 16];
    if(address.value==callback_return_.value+0xe0)return "NT syscall return";
    if(address.value==callback_return_.value+detail::vectored_fast::return_offset)return "VEH 本地派送返回";
    if(address.value==callback_return_.value+detail::seh_fast::return_offset)return "SEH 本地派送返回";
    if(address.value==callback_return_.value+0x60)return "CFG call target 檢查";
    if(address.value==callback_return_.value+0x70)return "CFG dispatch";
    if (address.value == callback_return_.value+0xa0) return "Windows 強制執行緒結束";
    if (address == thread_start_) return "Windows 執行緒啟動";
    if (address.value == callback_return_.value+0x80) return "Windows 執行緒結束（0）";
    if (address == thread_return_) return "Windows 執行緒返回";
    if (address == process_exit_retry_) return "Windows 程序結束等待";
    if (address == exception_entry_) return "Windows 例外派送";
    if (address == callback_return_) return "客體 callback 返回";
    if (address == startup_entry_) return "PE TLS 啟動";
    if (!handles(address)) return {};
    const auto index = (address.value - stub_base_.value) / 16;
    return index < services.size() ? services[index].name : runtime_service_descriptors()[index - services.size()].symbol;
}
bool same_readonly_module_store(const std::shared_ptr<FileMappingState>&, const std::shared_ptr<FileMappingState>&) noexcept;
bool WindowsServices::same_state(const WindowsServices& other) const {
    if(bool(crt_locale_contexts_)!=bool(other.crt_locale_contexts_) ||
       (crt_locale_contexts_ && *crt_locale_contexts_!=*other.crt_locale_contexts_))return false;
    // 開啟中的更新／備份交易包含宿主檔案生命期，不視為可任意複製的 deterministic 狀態。
    if(!resource_updates_.empty() || !other.resource_updates_.empty() || !file_backups_.empty() || !other.file_backups_.empty() || !recent_document_calls_.empty() || !other.recent_document_calls_.empty())return false;
    if(runtime_.machine_clock || other.runtime_.machine_clock)return false; // 共用機器 UTC 含跨程序狀態。
    if(detached_console_!=other.detached_console_)return false;
    if(filesystem_.certificate_roots_file()!=other.filesystem_.certificate_roots_file())return false;
    if(native_operations_!=other.native_operations_ || next_native_operation_!=other.next_native_operation_)return false;
    if(native_v8_aborted_!=other.native_v8_aborted_ || native_v8_ || other.native_v8_)return false; // 原生 V8 heap／callback 棧不能視為可複製的客體狀態。
    if(native_libraries_.configuration()!=other.native_libraries_.configuration())return false;
    if(authentication_backend_ || other.authentication_backend_)return false;
    if(com_running_table_ || other.com_running_table_)return false; // ROT 含跨程序機器資料，不能當成 deterministic 複本。
    if(com_rpc_ || other.com_rpc_)return false; // IPC 端點與 peer lifetime 不是客體狀態複本。
    if(dhcp_backend_ || other.dhcp_backend_)return false;
    if(printing_ || other.printing_)return false; // PDF 印表機含共用可變工作狀態。
    if(etw_class_callbacks_!=other.etw_class_callbacks_)return false;
    if(!etw_sessions_.empty() || !other.etw_sessions_.empty() || !etw_consumers_.empty() || !other.etw_consumers_.empty() ||
       !etw_processes_.empty() || !other.etw_processes_.empty() || !etw_callbacks_.empty() || !other.etw_callbacks_.empty() ||
       !etw_enable_waits_.empty() || !other.etw_enable_waits_.empty())return false; // ETW 原生檔案與執行中的 callback 不宣告分支等價。
    if(minidump_ || other.minidump_)return false; // 正在客體回呼中的 dump 不宣告可作分支等價比較。
    if(!same_ole_streams(other))return false;
    if(!same_storage(other))return false;
    if(!same_msi(other))return false;
    if(!same_esent(other))return false;
    if(demangle_ || other.demangle_)return false; // 客體配置回呼含共用可變狀態。
    if(device_configuration_ || other.device_configuration_)return false; // 原生裝置快照與 SetupAPI 集合不可假設為 deterministic 複本。
    if(bluetooth_ || other.bluetooth_)return false; // 原生請求、訂閱與 GATT 快取含外部生命週期。
    if(wlan_ || other.wlan_ || wlan_backend_ || other.wlan_backend_)return false; // WLAN 工作與通知含外部生命週期，不能視為可複製狀態。
    if(machine_shutdown_ || other.machine_shutdown_)return false; // 共用關機狀態不可作 deterministic 分支等價比較。
    if(std::any_of(consoles_.begin(),consoles_.end(),[](const auto& console){return console!=nullptr;}) ||
       std::any_of(other.consoles_.begin(),other.consoles_.end(),[](const auto& console){return console!=nullptr;}))return false;
    if(threadpool_ || other.threadpool_)return false; // 回呼池含共用可變狀態，不宣告可作 deterministic 複本比較。
    // 原生裝置與解碼 session 屬外部資源，不可當成可複製的 deterministic 狀態。
    if (!autoproxy_.empty() || !other.autoproxy_.empty())return false;
    if(!proxy_resolvers_.empty() || !other.proxy_resolvers_.empty() || !http_callbacks_.empty() || !other.http_callbacks_.empty())return false;
    if(proxy_result_allocations_!=other.proxy_result_allocations_)return false;
    if (acm_ || other.acm_ || media_foundation_ || other.media_foundation_ || wasapi_ || other.wasapi_ || !wave_outputs_.empty() || !other.wave_outputs_.empty() || !wave_inputs_.empty() || !other.wave_inputs_.empty() || audio_input_backend_ || other.audio_input_backend_ || !wave_callbacks_.empty() || !other.wave_callbacks_.empty())return false;
    if (!midi_inputs_.empty() || !other.midi_inputs_.empty())return false;
    if (!midi_outputs_.empty() || !other.midi_outputs_.empty())return false;
    if (midi_device_volume_!=other.midi_device_volume_)return false;
    if (!power_requests_.empty() || !other.power_requests_.empty())return false;
    // KTM 交易會在提交時改動宿主檔案，PDH 取樣讀取宿主即時資料；兩者都不宣告可作分支等價比較。
    if(transactions_open() || other.transactions_open() || pdh_ || other.pdh_)return false;
    if(privilege_acquisitions_!=other.privilege_acquisitions_ || wer_runtime_modules_!=other.wer_runtime_modules_ || gpu_scheduling_classes_!=other.gpu_scheduling_classes_)return false;
    if(dde_ || other.dde_)return false; // DDEML 實例含客體回呼與資料 handle 的共用可變狀態。
    if(winrt_class_factories_!=other.winrt_class_factories_ || winrt_factory_cookies_!=other.winrt_factory_cookies_ || apartment_shutdowns_!=other.apartment_shutdowns_)return false;
    if(url_security_managers_!=other.url_security_managers_ || url_security_table_!=other.url_security_table_ || dxva2_managers_!=other.dxva2_managers_ || dxva2_services_!=other.dxva2_services_ ||
       dxva2_manager_table_!=other.dxva2_manager_table_ || dxva2_decoder_table_!=other.dxva2_decoder_table_ || dxva2_processor_table_!=other.dxva2_processor_table_)return false;
    if(network_incidents_!=other.network_incidents_ || font_packages_!=other.font_packages_ || next_font_package_!=other.next_font_package_)return false;
    if(com_spy_operations_!=other.com_spy_operations_ || com_spies_!=other.com_spies_ || com_spy_bypass_!=other.com_spy_bypass_ ||
       next_com_spy_operation_!=other.next_com_spy_operation_ || next_com_spy_cookie_!=other.next_com_spy_cookie_ || touch_injection_feedback_!=other.touch_injection_feedback_)return false;
    if(power_notification_backend_ || other.power_notification_backend_ || !power_notifications_.empty() || !other.power_notifications_.empty())return false;
    if(data_protection_ || other.data_protection_)return false;
    if((runtime_.network.external_io && !shared_tokens_.empty()) || (other.runtime_.network.external_io && !other.shared_tokens_.empty()))return false;
    if(power_monitor_ || other.power_monitor_)return false; // 原生電源來源不能宣告 deterministic 分支等價。
    if (!address_notifications_.empty() || !other.address_notifications_.empty())return false;
    if (!canceled_http_io_.empty() || !other.canceled_http_io_.empty())return false;
    if (!same_readonly_module_store(mappings_, other.mappings_) || processes_ || other.processes_ || !opengl_.contexts.empty() || !other.opengl_.contexts.empty() || !rasters_.empty() || !other.rasters_.empty() || dmusic_ || other.dmusic_ || dsound_ || other.dsound_ || dinput_ || other.dinput_ || d3d9_ || other.d3d9_ || d3d11_ || other.d3d11_ || dwrite_ || other.dwrite_ || runtime_.host_clock || other.runtime_.host_clock) return false;
    if(opengl_.pixel_formats!=other.opengl_.pixel_formats || opengl_.swap_intervals!=other.opengl_.swap_intervals || opengl_.current!=other.opengl_.current || opengl_.next_context!=other.opengl_.next_context || opengl_.completed!=other.opengl_.completed)return false;
    if (unresolved_imports_ != other.unresolved_imports_) return false;
    if (threads_ != other.threads_) return false;
    if(registry_notifications_!=other.registry_notifications_ || next_registry_notification_!=other.next_registry_notification_)return false;
    if(timer_workers_exhausted_!=other.timer_workers_exhausted_ || timer_queues_!=other.timer_queues_ || queue_timers_!=other.queue_timers_ || next_timer_queue_handle_!=other.next_timer_queue_handle_)return false;
    if(debug_object_handles_!=other.debug_object_handles_ || debug_object_records_!=other.debug_object_records_)return false;
    if(reserve_object_handles_!=other.reserve_object_handles_ || alerted_threads_!=other.alerted_threads_ || native_alertable_waits_!=other.native_alertable_waits_ || rtl_translations_!=other.rtl_translations_)return false;
    if(wait_completion_handles_!=other.wait_completion_handles_ || wait_completion_packets_!=other.wait_completion_packets_ || wait_completion_targets_!=other.wait_completion_targets_)return false;
    if(registered_waits_!=other.registered_waits_ || wait_workers_!=other.wait_workers_ || next_registered_wait_!=other.next_registered_wait_ || pending_work_items_!=other.pending_work_items_)return false;
    if (gui_ != other.gui_) return false;
    if(font_enumerations_!=other.font_enumerations_)return false;
    if (exceptions_ != other.exceptions_) return false;
    if (runtime_ != other.runtime_) return false;
    if(live_stdio_!=other.live_stdio_ || parent_stdio_!=other.parent_stdio_ || live_input_eof_!=other.live_input_eof_)return false;
    if(serial_ports_!=other.serial_ports_ || native_serial_paths_!=other.native_serial_paths_ || serial_ports_scanned_!=other.serial_ports_scanned_)return false;
    if (stdout_ != other.stdout_ || stderr_ != other.stderr_ || last_error_ != other.last_error_ ||
        next_handle_ != other.next_handle_ || next_allocation_ != other.next_allocation_ || allocations_ != other.allocations_ || free_heap_blocks_ != other.free_heap_blocks_ || free_heap_sizes_ != other.free_heap_sizes_ ||
        heap_quick_blocks_ != other.heap_quick_blocks_ || heap_quick_bins_ != other.heap_quick_bins_ || heap_quick_pages_ != other.heap_quick_pages_ || heap_slack_ != other.heap_slack_ ||
        standard_open_ != other.standard_open_ || initialized_ != other.initialized_ || files_.size() != other.files_.size()) return false;
    for (const auto& [handle, file] : files_) {
        const auto found = other.files_.find(handle);
        if(file.native || file.pipe || file.serial || file.hid || (found!=other.files_.end() && (found->second.native || found->second.pipe || found->second.serial || found->second.hid)))return false;
        if (found == other.files_.end() || file.key != found->second.key || file.object != found->second.object ||
            file.path != found->second.path || *file.directory != *found->second.directory || file.completion_port != found->second.completion_port || file.completion_key != found->second.completion_key || file.completion_modes != found->second.completion_modes || file.io_signaled != found->second.io_signaled || file.sharing != found->second.sharing || file.metadata != found->second.metadata || file.access != found->second.access || file.mode != found->second.mode || *file.bytes != *found->second.bytes) return false;
    }
    return true;
}
unsigned WindowsServices::runtime_compute_boundary(GuestAddress address) const noexcept {
    if(address.value>=stub_base_.value && address.value-stub_base_.value<services.size()*16 &&
       (address.value-stub_base_.value)%16==0){
        // 固定 kernel32 表與延伸 descriptor 使用同一分類入口；熱呼叫不逐次比對名稱。
        static constexpr auto classes=[] {
            std::array<std::uint8_t,services.size()> result{};
            for(std::size_t index=0;index<services.size();++index){
                const auto name=services[index].name;
                if(name=="GetProcessHeap" || name=="HeapAlloc" || name=="HeapReAlloc" ||
                   name=="HeapFree" || name=="HeapSize" || name=="HeapValidate")result[index]=8;
            }
            return result;
        }();
        return classes[(address.value-stub_base_.value)/16];
    }
    const auto runtime_begin=stub_base_.value+services.size()*16;
    const auto runtime_table=runtime_service_descriptors();
    if(address.value<runtime_begin || address.value-runtime_begin>=runtime_table.size()*16 || (address.value-runtime_begin)%16)return 0;
    // descriptor 表在程序期間固定；首次使用時分類一次，之後每次呼叫只做索引。
    static const auto classes=[runtime_table] {
        constexpr std::array string_operations{"strlen","strcmp","strncmp","strcpy","strncpy",
            "strchr","strrchr","strstr","strcat","strncat","wcscat","wcsncat","_errno"};
        constexpr std::array thread_operations{"TlsAlloc","TlsFree","TlsGetValue","TlsGetValue2","TlsSetValue",
            // 臨界區與條件變數喚醒只改程序內鎖表與客體結構；競爭時與 SRW 一樣經 schedule 等待。
            // SleepConditionVariable* 有逾時，期限需要入口更新的時鐘，仍走完整入口。
            "InitializeSRWLock","AcquireSRWLockExclusive","AcquireSRWLockShared",
            "TryAcquireSRWLockExclusive","TryAcquireSRWLockShared","ReleaseSRWLockExclusive","ReleaseSRWLockShared"};
        constexpr std::array identity_operations{"GetCurrentThreadId","GetCurrentProcessId","GetCurrentThread","GetCurrentProcess"};
        constexpr std::array allocation_operations{"malloc","calloc","realloc","_recalloc","free","_msize","__dllonexit",
            "_aligned_malloc","_aligned_realloc","_aligned_free","_aligned_offset_malloc",
            "_aligned_offset_realloc","_aligned_recalloc","_aligned_offset_recalloc","_aligned_msize"};
        static const bool cs_boundary=[] {const auto* setting=std::getenv("X64ARM_CS_BOUNDARY");return !setting || std::string_view(setting)!="0";}();
        constexpr std::array cs_operations{"InitializeCriticalSection","InitializeCriticalSectionAndSpinCount","InitializeCriticalSectionEx",
            "EnterCriticalSection","TryEnterCriticalSection","LeaveCriticalSection","WakeConditionVariable","WakeAllConditionVariable"};
        static const bool time_boundary=[] {const auto* setting=std::getenv("X64ARM_TIME_BOUNDARY");return !setting || std::string_view(setting)!="0";}();
        constexpr std::array time_operations{"QueryPerformanceCounter","QueryPerformanceFrequency","GetSystemTimeAsFileTime","GetTickCount"};
        static const bool resident_compute=[] {const auto* setting=std::getenv("X64ARM_RESIDENT_COMPUTE_SERVICES");return !setting || std::string_view(setting)!="0";}();
        constexpr std::array once_operations{"InitOnceInitialize","InitOnceBeginInitialize","InitOnceComplete","InitOnceExecuteOnce"};
        constexpr std::array extended_time_operations{"GetTickCount64","GetSystemTimePreciseAsFileTime",
            "QueryUnbiasedInterruptTime","QueryUnbiasedInterruptTimePrecise"};
        static const bool fls_boundary=[] {const auto* setting=std::getenv("X64ARM_FLS_BOUNDARY");return !setting || std::string_view(setting)!="0";}();
        static const bool crt_compute=[] {const auto* setting=std::getenv("X64ARM_CRT_COMPUTE_BOUNDARY");return !setting || std::string_view(setting)!="0";}();
        constexpr std::array compute_operations{"sprintf","vsprintf","sprintf_s","vsprintf_s","swprintf_s","vswprintf_s",
            "snprintf","vsnprintf","_snprintf","_vsnprintf","_snwprintf","_vsnwprintf","_snprintf_s","_vsnprintf_s","_snwprintf_s","_vsnwprintf_s",
            "_scprintf","_vscprintf","_scwprintf","_vscwprintf",
            "__stdio_common_vsprintf","__stdio_common_vsprintf_s","__stdio_common_vsnprintf_s","__stdio_common_vsprintf_p",
            "__stdio_common_vswprintf","__stdio_common_vswprintf_s","__stdio_common_vsnwprintf_s","__stdio_common_vswprintf_p",
            "strtod","strtof","strtol","strtoul","strtoll","strtoull","_strtoi64","_strtoui64",
            "wcstod","wcstof","wcstol","wcstoul","wcstoll","wcstoull","_wcstoi64","_wcstoui64"};
        constexpr std::array conversion_operations{"strtod","strtof","strtol","strtoul","strtoll","strtoull","_strtoi64","_strtoui64",
            "wcstod","wcstof","wcstol","wcstoul","wcstoll","wcstoull","_wcstoi64","_wcstoui64"};
        constexpr std::array pointer_operations{"EncodePointer","DecodePointer","RtlEncodePointer","RtlDecodePointer","_encode_pointer","_decode_pointer","_encoded_null"};
        constexpr std::array caret_operations{"CreateCaret","DestroyCaret","ShowCaret","HideCaret","SetCaretPos","GetCaretPos"};
        static const bool region_boundary=[] {const auto* value=std::getenv("X64ARM_GUI_REGION_BOUNDARY");return !value || std::string_view(value)!="0";}();
        constexpr std::array region_operations{"ValidateRect","ValidateRgn","ExcludeUpdateRgn"};
        constexpr std::array shell_text_operations{"PathFindNextComponentA","PathFindNextComponentW",
            "PathMatchSpecA","PathMatchSpecW","PathMatchSpecExA","PathMatchSpecExW",
            "StrCmpA","StrCmpW","StrCmpIA","StrCmpIW","StrCmpNA","StrCmpNW","StrCmpNIA","StrCmpNIW",
            "StrStrA","StrStrW","StrStrIA","StrStrIW","StrStrNW","StrStrNIW","StrRStrA","StrRStrW","StrRStrIA","StrRStrIW"};
        constexpr std::array image_codec_queries{"GdipGetImageEncodersSize","GdipGetImageEncoders","GdipGetImageDecodersSize","GdipGetImageDecoders",
            "GdipGetEncoderParameterListSize","GdipGetEncoderParameterList"};
        constexpr std::array automation_date_operations{"VarUdateFromDate","VarDateFromUdate","VarDateFromUdateEx",
            "VariantTimeToSystemTime","SystemTimeToVariantTime","VariantTimeToDosDateTime","DosDateTimeToVariantTime"};
        std::vector<std::uint8_t> result(runtime_table.size());
        for(std::size_t index=0;index<runtime_table.size();++index){
            const auto& descriptor=runtime_table[index];
            // 寫入 stderr 與傳遞 SIGABRT 都可能切換客體回呼，須經完整服務邊界。
            if(descriptor.symbol.starts_with("?_Rng_abort@") || descriptor.symbol==msvcp_string_abi::invalid_argument)continue;
            const auto* string_entry=descriptor.family=="msvcp90.dll"?msvcp90_string::query_binding(descriptor.symbol):nullptr;
            if((descriptor.family=="crt" && (descriptor.symbol=="memcpy" || descriptor.symbol=="memmove" ||
                                             descriptor.symbol=="memset" || descriptor.symbol=="memcmp")) ||
               ((descriptor.family=="kernel32.dll" || descriptor.family=="ntdll.dll") && descriptor.symbol=="RtlMoveMemory"))result[index]=1;
            else if(descriptor.family=="crt" &&
                    std::find(string_operations.begin(),string_operations.end(),descriptor.symbol)!=string_operations.end())result[index]=2;
            else if(resident_compute && descriptor.family=="user32.dll" &&
                    std::find(caret_operations.begin(),caret_operations.end(),descriptor.symbol)!=caret_operations.end())result[index]=12;
            else if(resident_compute && region_boundary && descriptor.family=="user32.dll" &&
                    std::find(region_operations.begin(),region_operations.end(),descriptor.symbol)!=region_operations.end())result[index]=12;
            else if(resident_compute && ((descriptor.family=="oleaut32.dll" &&
                    std::find(automation_date_operations.begin(),automation_date_operations.end(),descriptor.symbol)!=automation_date_operations.end()) ||
                    ((descriptor.family=="kernel32.dll" || descriptor.family=="version.dll") &&
                     (descriptor.symbol=="VerLanguageNameA" || descriptor.symbol=="VerLanguageNameW"))))result[index]=13;
            else if(resident_compute && std::find(pointer_operations.begin(),pointer_operations.end(),descriptor.symbol)!=pointer_operations.end())result[index]=14;
            // HID parser 僅處理客體預解析資料與報告緩衝區；裝置 IO 的 HidD_* 保留宿主服務。i8042 轉換會呼叫客體插入回呼，走完整入口。
            // checked operator[] 的宿主路徑可呼叫客體並暫停；常駐的客體實作自行處理同一回呼。
            else if(resident_compute && ((descriptor.family=="msvcp90.dll" && (!string_entry || string_entry->op!=msvcp90_string::Op::Index) &&
                     !msvcp_iostream::family(descriptor.symbol) && !msvcp_iostream::bound_member_family(descriptor.symbol) && !msvcp_fstream::family(descriptor.symbol) && !msvcp_filebuf::lifetime_family(descriptor.symbol) && !msvcp_filebuf::attachment_family(descriptor.symbol) && !msvcp_filebuf::transfer_family(descriptor.symbol) && !msvcp_filebuf::buffering_family(descriptor.symbol) &&
                     !msvcp_filebuf::access_family(descriptor.symbol) && !msvcp_stringbuf::family(descriptor.symbol) && !msvcp_string_stream::family(descriptor.symbol) && !msvcp_ctype_lifetime::find(90,descriptor.symbol,true) && !msvcp_ctype_lifetime::find(90,descriptor.symbol,false) &&
                     !msvcp_classic::find(90,descriptor.symbol,true) && !msvcp_classic::find(90,descriptor.symbol,false) &&
                     !msvcp_locimp::attachment(msvcp_detail::stream_version(descriptor.family),descriptor.symbol) &&
                     msvcp_cvt_links::locale_kind(90,descriptor.symbol)<0 && !msvcp_cvt_links::file(90,descriptor.symbol) && !msvcp_legacy_cvt::find(90,descriptor.symbol) && !msvcp_legacy_codecvt::find(90,descriptor.symbol) && !msvcp90_stream::family(descriptor.symbol) && !msvcp_legacy_locale::member(90,descriptor.symbol) && !descriptor.symbol.starts_with("?_Fiopen@") &&
                     !msvcp_locinfo_lifetime::legacy_binding(descriptor.family,descriptor.symbol,true) &&
                     !msvcp_locinfo_lifetime::legacy_binding(descriptor.family,descriptor.symbol,false)) || (descriptor.family=="hid.dll" && descriptor.symbol.starts_with("HidP_") && !descriptor.symbol.starts_with("HidP_Translate")) ||
                    ((descriptor.family=="shlwapi.dll" || descriptor.family=="shell32.dll") && std::find(shell_text_operations.begin(),shell_text_operations.end(),descriptor.symbol)!=shell_text_operations.end()) ||
                    (descriptor.family=="gdiplus.dll" && std::find(image_codec_queries.begin(),image_codec_queries.end(),descriptor.symbol)!=image_codec_queries.end())))result[index]=15;
            else if(scalar_math_operation(descriptor))result[index]=3;
            else if(descriptor.family=="kernel32.dll" &&
                    std::find(thread_operations.begin(),thread_operations.end(),descriptor.symbol)!=thread_operations.end())result[index]=4;
            // 臨界區與條件變數喚醒只改程序內鎖表與客體結構；競爭時與 SRW 一樣經 schedule 等待。
            // SleepConditionVariable* 有逾時，期限需要入口更新的時鐘，仍走完整入口。
            else if(cs_boundary && descriptor.family=="kernel32.dll" &&
                    std::find(cs_operations.begin(),cs_operations.end(),descriptor.symbol)!=cs_operations.end())result[index]=4;
            // 計時查詢只需要入口的時鐘同步（machine clock 準備與 retired），不需 GUI 資源、HTTP 輪詢等其餘前置處理。
            else if(time_boundary && descriptor.family=="kernel32.dll" &&
                    (std::find(time_operations.begin(),time_operations.end(),descriptor.symbol)!=time_operations.end() ||
                     (resident_compute && std::find(extended_time_operations.begin(),extended_time_operations.end(),descriptor.symbol)!=extended_time_operations.end())))result[index]=9;
            else if(time_boundary && resident_compute && descriptor.family=="kernel32.dll" &&
                    (descriptor.symbol=="GetSystemTime" || descriptor.symbol=="GetLocalTime"))result[index]=11;
            // once 的競爭與回呼仍由原 provider 更新 context／epoch；完整狀態邊界
            // 可直接續行成功查詢，也可將等待、回呼或映射變更交回既有協調流程。
            else if(resident_compute && descriptor.family=="kernel32.dll" &&
                    std::find(once_operations.begin(),once_operations.end(),descriptor.symbol)!=once_operations.end())result[index]=4;
            // FLS 取值／設值只讀寫目前執行緒的 FLS 陣列，與 TLS 同屬執行緒邊界；FlsAlloc／FlsFree 涉及回呼仍走完整入口。
            else if(fls_boundary && descriptor.family=="kernel32.dll" &&
                    (descriptor.symbol=="FlsGetValue" || descriptor.symbol=="FlsGetValue2" || descriptor.symbol=="FlsSetValue"))result[index]=4;
            else if(descriptor.family=="kernel32.dll" &&
                    std::find(identity_operations.begin(),identity_operations.end(),descriptor.symbol)!=identity_operations.end())result[index]=5;
            else if(descriptor.family=="crt" &&
                    std::find(allocation_operations.begin(),allocation_operations.end(),descriptor.symbol)!=allocation_operations.end())result[index]=6;
            else if(crt_character_operation(descriptor))result[index]=7;
            // 寫入緩衝區的格式化與字串轉數值：只讀寫客體記憶體、errno 與 invalid-parameter 回呼，
            // 不碰 LastError、GUI、I/O 或排程；轉換家族另列 10，沿用同一 provider。
            // 格式化的完整 FP 常駐邊界已有實測退步，先保留既有入口並最佳化服務本體。
            else if(crt_compute && descriptor.family=="crt" &&
                    std::find(compute_operations.begin(),compute_operations.end(),descriptor.symbol)!=compute_operations.end())
                result[index]=std::find(conversion_operations.begin(),conversion_operations.end(),descriptor.symbol)!=conversion_operations.end()?10:8;
        }
        return result;
    }();
    const auto boundary=classes[(address.value-runtime_begin)/16];
    return x86_ && boundary==10?8:boundary;
}
bool WindowsServices::x86_heap_compute_boundary(GuestAddress address) const noexcept {
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_X86_HEAP_BOUNDARY");
        return !setting || std::string_view(setting)!="0";}();
    // 只接入已核對 WindowsCall 的 Win32 heap 家族。HeapLock 等待與 SEH 清理保留完整入口；
    // 不讀取客體參數來猜測是否阻塞，也不讓客體回呼跨過未完成的例外邊界。
    return enabled && x86_ && initialized_ && trace_services_.empty() && !startup_profile::enabled() &&
        !runtime_.forced_exit_code() && !threads_.yield && runtime_.heap_locks.empty() &&
        exceptions_.stack.empty() && runtime_compute_boundary(address)==8;
}
bool d3d11_local_reflection_enabled() noexcept; // windows_d3d11.cpp
namespace {
// D3D11 裝置內容（ID3D11DeviceContext）方法與 COM 生命週期是遊戲每幀上千次的呼叫：只操作圖形物件表與
// Metal 後端，不執行巢狀客體碼，也不涉及檔案安全內容、網路輪詢、GUI 資源峰值或機器時鐘。這些呼叫改走
// 輕量入口並納入常駐服務，不再每次離開常駐執行器。Effects、DXGI 呈現與 D3DCompile（含 include 回呼）
// 維持完整入口。X64ARM_GRAPHICS_RESIDENT=0 關閉。
bool graphics_context_service(std::size_t runtime_index) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_GRAPHICS_RESIDENT");return !value || std::string_view(value)!="0";}();
    static const std::vector<bool> table=[] {
        constexpr std::string_view methods[]{"QueryInterface","AddRef","Release","GetDevice","GetPrivateData","SetPrivateData","SetPrivateDataInterface","VSSetConstantBuffers","PSSetShaderResources","PSSetShader","PSSetSamplers","VSSetShader","DrawIndexed","Draw","Map","Unmap","PSSetConstantBuffers","IASetInputLayout","IASetVertexBuffers","IASetIndexBuffer","DrawIndexedInstanced","DrawInstanced","GSSetConstantBuffers","GSSetShader","IASetPrimitiveTopology","VSSetShaderResources","VSSetSamplers","Begin","End","GetData","SetPredication","GSSetShaderResources","GSSetSamplers","OMSetRenderTargets","OMSetRenderTargetsAndUnorderedAccessViews","OMSetBlendState","OMSetDepthStencilState","SOSetTargets","DrawAuto","DrawIndexedInstancedIndirect","DrawInstancedIndirect","Dispatch","DispatchIndirect","RSSetState","RSSetViewports","RSSetScissorRects","CopySubresourceRegion","CopyResource","UpdateSubresource","CopyStructureCount","ClearRenderTargetView","ClearUnorderedAccessViewUint","ClearUnorderedAccessViewFloat","ClearDepthStencilView","GenerateMips","SetResourceMinLOD","GetResourceMinLOD","ResolveSubresource","ExecuteCommandList","HSSetShaderResources","HSSetShader","HSSetSamplers","HSSetConstantBuffers","DSSetShaderResources","DSSetShader","DSSetSamplers","DSSetConstantBuffers","CSSetShaderResources","CSSetUnorderedAccessViews","CSSetShader","CSSetSamplers","CSSetConstantBuffers","VSGetConstantBuffers","PSGetShaderResources","PSGetShader","PSGetSamplers","VSGetShader","PSGetConstantBuffers","IAGetInputLayout","IAGetVertexBuffers","IAGetIndexBuffer","GSGetConstantBuffers","GSGetShader","IAGetPrimitiveTopology","VSGetShaderResources","VSGetSamplers","GetPredication","GSGetShaderResources","GSGetSamplers","OMGetRenderTargets","OMGetRenderTargetsAndUnorderedAccessViews","OMGetBlendState","OMGetDepthStencilState","SOGetTargets","RSGetState","RSGetViewports","RSGetScissorRects","HSGetShaderResources","HSGetShader","HSGetSamplers","HSGetConstantBuffers","DSGetShaderResources","DSGetShader","DSGetSamplers","DSGetConstantBuffers","CSGetShaderResources","CSGetUnorderedAccessViews","CSGetShader","CSGetSamplers","CSGetConstantBuffers","ClearState","Flush","GetContextType","GetContextFlags","FinishCommandList"};
        const auto descriptors=runtime_service_descriptors();std::vector<bool> result(descriptors.size());
        for(std::size_t i=0;i<descriptors.size();++i)
            result[i]=descriptors[i].family=="internal-d3d11" && std::find(std::begin(methods),std::end(methods),descriptors[i].symbol)!=std::end(methods);
        return result;
    }();
    return enabled && runtime_index<table.size() && table[runtime_index];
}
// 可在其他 worker 執行期間完成（協調者本地或 worker 上）的 D3D11 方法：internal-d3d11 家族中排除會建立介面
// （QueryInterface、GetImmediateContext、命令列表、交換鏈與 DXGI 表面）、涉及視窗／輸出、裝置鎖、Effects／反射與
// 視訊的方法；實際物件種類與 Map／Unmap 的持久映射另由 d3d11_local_eligible 核對。裝置的資源、view、狀態物件、
// 著色器、輸入佈局與查詢建立會配置 heap，只在協調者本地執行（圖形 worker 不借用 heap，見 graphics_worker_service）。
bool device_creation_service(std::string_view symbol) noexcept {return detail::d3d11_device_creation_service(symbol);}
bool graphics_local_service(std::size_t runtime_index) noexcept {
    static const std::vector<bool> table=[] {
        // GetFullscreenState／Desc 只在圖形鎖下讀交換鏈狀態（UE 每幀一次），輸出頁由 graphics_worker_outputs_private 核對，不必回協調者。
        constexpr std::string_view prefixes[]{"Open","D3D","Fx","Present","Resize","SetFullscreen","Enum",
            "GetContainingOutput","GetBuffer","MakeWindowAssociation","GetWindowAssociation","Video","Decoder","Reflect"};
        // FinishCommandList／ExecuteCommandList：worker 上在預備槽足夠時完成，其餘由協調者本地完成（資格見 d3d11_local_eligible），
        // X64ARM_LOCAL_COMMAND_LISTS=0 恢復一律全停。
        // QueryInterface／GetImmediateContext：只在不必建立物件時本地完成（資格見 d3d11_local_eligible），其餘照舊由協調者處理。
        // X64ARM_D3D11_LOCAL_QI=0 恢復一律交回協調者。
        static const bool local_qi=[] {const auto* value=std::getenv("X64ARM_D3D11_LOCAL_QI");return !value || std::string_view(value)!="0";}();
        constexpr std::string_view names[]{"Enter","Leave"};
        constexpr std::string_view query_names[]{"QueryInterface","GetImmediateContext"};
        static const bool command_lists=[] {const auto* value=std::getenv("X64ARM_LOCAL_COMMAND_LISTS");return !value || std::string_view(value)!="0";}();
        const auto descriptors=runtime_service_descriptors();std::vector<bool> result(descriptors.size());
        for(std::size_t i=0;i<descriptors.size();++i){
            const auto symbol=descriptors[i].symbol;
            // 著色器反射的查詢（Reflect*）只在協調者本地完成（資格見 d3d11_local_eligible；worker 不執行，見 graphics_worker_service）。
            const bool reflection=d3d11_local_reflection_enabled() && symbol.starts_with("Reflect");
            result[i]=descriptors[i].family=="internal-d3d11" && (!symbol.starts_with("Create") || device_creation_service(symbol)) &&
                (reflection || std::none_of(std::begin(prefixes),std::end(prefixes),[&](auto prefix){return symbol.starts_with(prefix);})) &&
                std::find(std::begin(names),std::end(names),symbol)==std::end(names) &&
                (local_qi || std::find(std::begin(query_names),std::end(query_names),symbol)==std::end(query_names)) &&
                (command_lists || (symbol!="FinishCommandList" && symbol!="ExecuteCommandList"));
        }
        return result;
    }();
    return runtime_index<table.size() && table[runtime_index];
}
bool d3d12_worker_symbol(std::string_view symbol) noexcept;
bool d3d12_list_forced_full(std::string_view symbol) noexcept;
bool x86_graphics_parallel_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_X86_PARALLEL_GRAPHICS");return !value || std::string_view(value)!="0";}();
    return enabled;
}
}
bool d3d11_worker_create_enabled() noexcept; // windows_d3d11.cpp
bool d3d11_worker_create_service(std::string_view symbol) noexcept; // windows_d3d11.cpp
bool d3d12_worker_residency_service(std::string_view symbol) noexcept {
    // 獨立重播已確認鎖等待可下降。整輪幀時間改善待驗，僅在對照時啟用。
    static const bool enabled=[] {
        const auto* value=std::getenv("X64ARM_WORKER_D3D12_RESIDENCY");
        return value && std::string_view(value)=="1";
    }();
    return enabled && (symbol=="Device.MakeResident" || symbol=="Device.Evict" || symbol=="Device.SetResidencyPriority");
}
// 可直接在 worker 上執行的 D3D11 方法：與協調者本地路徑相同的家族。會寫客體記憶體的方法（Get*、Check*、Map）
// 由 worker 入口先核對參數指向的頁面都不是寫入時複製頁（見 graphics_worker_outputs_private），worker 的共用映射鎖下
// 不會私有化頁面、也就不需重整其他 worker 的原生 MMU；不符時交協調者本地路徑（獨占映射鎖，核心於服務後重整 MMU）。
// 平行模式下 RHI 執行緒的 D3D11 呼叫不再每次經信箱往返協調者。X64ARM_WORKER_GRAPHICS_SERVICE=0 關閉。
// D3D12 的 worker 路徑：與 D3D11 worker 相同在共用映射鎖＋圖形鎖下執行，與持獨占映射鎖的協調者本地服務、等待解析互斥；
// 全停服務執行時 worker 已停止。電馭判客的工作執行緒錄製命令清單每秒數萬次，原本每次都要經信箱往返協調者。
// X64ARM_WORKER_D3D12_SERVICE=0 關閉。
const WindowsServiceDescriptor* WindowsServices::d3d12_worker_service(GuestAddress address) const noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_WORKER_D3D12_SERVICE");return !value || std::string_view(value)!="0";}();
    if(!enabled || x86_ || !d3d12_)return nullptr;
    const auto begin=stub_base_.value+services.size()*16;
    if(address.value<begin || ((address.value-begin)&15U))return nullptr;
    const auto index=(address.value-begin)/16;const auto table=runtime_service_descriptors();
    if(index>=table.size())return nullptr;
    // 描述表固定：依索引預先判定（每次 worker 服務出口都會查詢數次，不逐次比對名稱）。
    // COM 引用計數另走 d3d12_worker_reference（只處理不銷毀物件的情況）。X64ARM_WORKER_D3D12_REFERENCE=0 關閉。
    static const std::vector<bool> worker=[] {
        static const bool references=[] {const auto* value=std::getenv("X64ARM_WORKER_D3D12_REFERENCE");return !value || std::string_view(value)!="0";}();
        const auto descriptors=runtime_service_descriptors();std::vector<bool> result(descriptors.size());
        for(std::size_t i=0;i<descriptors.size();++i){
            const auto symbol=descriptors[i].symbol;
            // 診斷（X64ARM_TRACE_WORKER_D3D12_MASK=<位元>，預設全開）：依類別決定是否在 worker 執行，二分平行語義差異用。
            // 1 命令清單錄製與 Allocator.Reset、2 描述元操作、4 ExecuteCommandLists、8 GetCompletedValue、16 其他只讀方法。
            static const unsigned mask=[] {const auto* value=std::getenv("X64ARM_TRACE_WORKER_D3D12_MASK");return value?static_cast<unsigned>(std::strtoul(value,nullptr,0)):31U;}();
            unsigned bit=16;
            if(symbol.starts_with("List.") || symbol=="Allocator.Reset")bit=1;
            else if(symbol.starts_with("Device.Copy") || symbol.starts_with("Device.Create") || symbol.starts_with("DescriptorHeap.Get") || symbol=="Device.GetDescriptorHandleIncrementSize")bit=2;
            else if(symbol=="Queue.ExecuteCommandLists")bit=4;
            else if(symbol=="Fence.GetCompletedValue")bit=8;
            // GetDevice（交換鏈除外：回傳的是命令佇列）走 d3d12_worker_get_device。X64ARM_WORKER_D3D12_GET_DEVICE=0 關閉。
            static const bool get_device=[] {const auto* value=std::getenv("X64ARM_WORKER_D3D12_GET_DEVICE");return !value || std::string_view(value)!="0";}();
            result[i]=descriptors[i].family=="internal-d3d12" && !d3d12_list_forced_full(symbol) && ((d3d12_worker_symbol(symbol) && (mask&bit)) || (references && (symbol.ends_with(".AddRef") || symbol.ends_with(".Release") ||
                    symbol=="Resource.Map" || symbol=="Resource.Unmap")) || (get_device && symbol.ends_with(".GetDevice") && !symbol.starts_with("Swap.")));
        }
        return result;
    }();
    return worker[index]?&table[index]:nullptr;
}
const WindowsServiceDescriptor* WindowsServices::graphics_worker_service(GuestAddress address) const noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_WORKER_GRAPHICS_SERVICE");return !value || std::string_view(value)!="0";}();
    if(!enabled || (x86_ && !x86_graphics_parallel_enabled()))return nullptr;
    const auto begin=stub_base_.value+services.size()*16;
    if(address.value<begin || ((address.value-begin)&15U))return nullptr;
    const auto index=(address.value-begin)/16;
    if(!graphics_local_service(index) || dxgi_guest_layers())return nullptr;
    // GetPrivateData 的輸出長度由客體決定，可能跨越參數核對涵蓋的頁面；建立方法會配置 heap。兩者留給協調者。
    // 依描述元索引一次建表（每次 worker 服務入口與核心出口都要查，原本每次約二十多次名稱比對）。
    static const std::vector<bool> coordinator_only=[] {
        const auto descriptors=runtime_service_descriptors();std::vector<bool> value(descriptors.size());
        // CreateBuffer 與 CreateTexture* 例外：介面槽取自預備池，worker 不配置 heap（見 d3d11_worker_create_service）。
        for(std::size_t i=0;i<descriptors.size();++i)value[i]=descriptors[i].symbol=="GetPrivateData" || descriptors[i].symbol.starts_with("Reflect") ||
            (device_creation_service(descriptors[i].symbol) && !d3d11_worker_create_service(descriptors[i].symbol));
        return value;
    }();
    if(coordinator_only[index])return nullptr;
    return &runtime_service_descriptors()[index];
}
namespace detail {
void d3d11_note_local_refusal(std::string_view symbol);
// worker 入口依 stub 位址取得延伸 runtime descriptor（固定 kernel32 表之後）；不是延伸 stub 時回傳 nullptr。
const WindowsServiceDescriptor* runtime_stub_descriptor(GuestAddress stub_base,GuestAddress address) noexcept {
    const auto begin=stub_base.value+services.size()*16;const auto table=runtime_service_descriptors();
    if(address.value<begin || ((address.value-begin)&15U) || (address.value-begin)/16>=table.size())return nullptr;
    return &table[(address.value-begin)/16];
}
// 介面方法（internal-* 描述）的名稱剛好也是系統 API（例如 ID3D11FunctionLinkingGraph::GetLastError、ITfMessagePump::PeekMessageW）。
// 只以名稱比對的快速路徑不適用，必須走方法自己的 provider。internal-nt-*／internal-native-* 是系統 API 的同義入口，維持原路徑。
bool stub_method_shadows_system_api(GuestAddress stub_base,GuestAddress address) noexcept {
    const auto* item=runtime_stub_descriptor(stub_base,address);
    if(!item || !item->family.starts_with("internal-") || item->family.starts_with("internal-nt-") || item->family.starts_with("internal-native-"))return false;
    const auto table=runtime_service_descriptors();
    static const std::unique_ptr<std::atomic<std::uint8_t>[]> known(new std::atomic<std::uint8_t>[table.size()]());
    auto& cell=known[static_cast<std::size_t>(item-table.data())];
    if(const auto value=cell.load(std::memory_order_relaxed))return value==2;
    static const auto names=[&] {
        std::unordered_set<std::string_view> out;out.reserve(16384);
        for(const auto& service:services)out.insert(service.name);
        for(const auto& entry:table)
            if(entry.family=="kernel32.dll" || entry.family=="user32.dll" || entry.family=="ntdll.dll" || entry.family=="gdi32.dll" || entry.family=="crt")out.insert(entry.symbol);
        return out;
    }();
    const bool shadows=names.contains(item->symbol);
    cell.store(shadows?2:1,std::memory_order_relaxed);
    return shadows;
}
// 服務 stub（固定表與延伸描述表）的索引與名稱；不是 16 位元組對齊的 stub 時索引為 SIZE_MAX、名稱為空。與 name() 對 stub 的結果
// 相同，但略過回呼、控制項與未解析匯入等範圍判斷（worker 服務入口每次呼叫都要查）。
std::size_t stub_service_count() noexcept {return services.size()+runtime_service_descriptors().size();}
std::size_t stub_service_index(GuestAddress stub_base,GuestAddress address) noexcept {
    if(address.value<stub_base.value || ((address.value-stub_base.value)&15U))return SIZE_MAX;
    const auto index=(address.value-stub_base.value)/16;
    return index<services.size()+runtime_service_descriptors().size()?static_cast<std::size_t>(index):SIZE_MAX;
}
std::string_view stub_service_symbol(GuestAddress stub_base,GuestAddress address) noexcept {
    const auto index=stub_service_index(stub_base,address);
    if(index==SIZE_MAX)return {};
    return index<services.size()?services[index].name:runtime_service_descriptors()[index-services.size()].symbol;
}
}
#ifdef X64ARM_HOST_SERVICES_RESIDENT_SERVICE
bool WindowsServices::resident_service(GuestAddress address) const noexcept {
    if(trace_services_.empty() && !startup_profile::enabled() && !runtime_.forced_exit_code()){
        const auto begin=stub_base_.value+services.size()*16;
        if(address.value>=begin && !((address.value-begin)&15U) && graphics_context_service((address.value-begin)/16) &&
           !dxgi_guest_layers())return true;
    }
    // 第一次初始化編碼金鑰需要隨機來源，保留宿主慢路徑；其後只做程序狀態讀取與 rotate／xor。
    const auto boundary=runtime_compute_boundary(address);
    if(boundary==14 && !runtime_.pointer_cookie)return false;
    // 與 invoke 使用相同動態資格。Win32 的整數時鐘查詢沿用 Win64 的計時服務。
    if(x86_){
        if(boundary==9 || boundary==12 || boundary==13 || boundary==14 || boundary==15)return initialized_ && trace_services_.empty() && !startup_profile::enabled() &&
            !runtime_.forced_exit_code() && !threads_.yield && runtime_.heap_locks.empty() && exceptions_.stack.empty();
        // SSE2 CRT helper：純量值進出、不配置不回呼；核心純量本體不符資格時沿受管理 FP 邊界的完整 provider 完成。
        if(boundary==3 && resident_scalar_service(address))return initialized_ && trace_services_.empty() && !startup_profile::enabled() &&
            !runtime_.forced_exit_code();
        return x86_heap_compute_boundary(address);
    }
    if(!trace_services_.empty() || startup_profile::enabled() || runtime_.forced_exit_code())return false;
    // 只推進排序／搜尋狀態並準備下一個比較器，沒有在宿主內執行巢狀客體碼。
    // 由共用葉節點邊界物化完整狀態；映射／排程變動與例外仍交既有核心處理。
    if(address==callback_return_ && reusable_sort_callback()){
        static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_CRT_RESIDENT_SORT");return !setting || std::string_view(setting)!="0";}();
        return enabled;
    }
    // 程序期間固定的家族政策與開關一次物化；共用一個初始化守衛。
    if((boundary==12 || boundary==13 || boundary==14 || boundary==15) && (!initialized_ || threads_.yield ||
       !runtime_.heap_locks.empty() || !exceptions_.stack.empty()))return false;
    // 一般呼叫直接索引，動態資格仍在上方逐次核對。
    static const auto policies=[] {
        const auto enabled=[](const char* name){const auto* value=std::getenv(name);return !value || std::string_view(value)!="0";};
        struct Policies {std::array<bool,16> classes{};bool indexed{};};
        Policies policy;
        policy.indexed=enabled("X64ARM_RESIDENT_COMPUTE_SERVICES");
        if(!policy.indexed)return policy;
        auto& result=policy.classes;
        result[1]=enabled("X64ARM_CRT_MEMORY");
        result[2]=enabled("X64ARM_CRT_STRINGS");
#ifdef X64ARM_HOST_SERVICES_RESIDENT_HOST_FP
        result[3]=scalar_math_requested();
#endif
        result[4]=enabled("X64ARM_THREAD_BOUNDARY");
        result[5]=enabled("X64ARM_IDENTITY_BOUNDARY");
        result[6]=enabled("X64ARM_ALLOCATION_BOUNDARY");
        result[7]=crt_character_requested();
        // 0 與固定 Heap／格式化類別 8 保持關閉；9～11 只可能來自
        // 已通過位址、對齊及 descriptor 範圍檢查的延伸表。
        result[9]=result[10]=result[11]=result[12]=result[13]=result[14]=result[15]=true;
        return policy;
    }();
    if(policies.indexed)return boundary<policies.classes.size() && policies.classes[boundary];
    if(boundary==1){
        static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_CRT_MEMORY");return !setting || std::string_view(setting)!="0";}();
        return enabled;
    }
    if(boundary==2){
        static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_CRT_STRINGS");return !setting || std::string_view(setting)!="0";}();
        return enabled;
    }
    if(boundary==4){
        static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_THREAD_BOUNDARY");return !setting || std::string_view(setting)!="0";}();
        return enabled;
    }
    if(boundary==5){
        static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_IDENTITY_BOUNDARY");return !setting || std::string_view(setting)!="0";}();
        return enabled;
    }
    if(boundary==6){
        static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_ALLOCATION_BOUNDARY");return !setting || std::string_view(setting)!="0";}();
        return enabled;
    }
    if(boundary==7)return crt_character_requested();
#ifdef X64ARM_HOST_SERVICES_RESIDENT_HOST_FP
    if(boundary==3)return scalar_math_requested();
#endif
    return false;
}
#endif
#ifdef X64ARM_HOST_SERVICES_RESIDENT_HOST_FP
bool WindowsServices::resident_service_host_fp(GuestAddress address) const noexcept {
    const auto boundary=runtime_compute_boundary(address);
    // 非 C locale 可進入 ICU；沿用 SDK 的宿主 FP 邊界，不假設外部函式完全不碰浮點環境。
    // 數值轉換自行套用客體捨入模式，日期轉換會進宿主 libc，沿用完整 FP 邊界。
    // 純整數的 counter／tick／FILETIME 查詢不切換 FPCR，也不重建客體 FP 核准狀態。
    // Shell 語系比較也會進 ICU，與同類的 locale 服務一起保存宿主浮點環境。
    return boundary==3 || boundary==7 || boundary==13 || boundary==15 || (!x86_ && (boundary==10 || boundary==11));
}
#endif
#ifdef X64ARM_HOST_SERVICES_MANAGED_FP
bool WindowsServices::resident_service_manages_fp(GuestAddress address) const noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_AOT_MANAGED_FP");return !value || std::string_view(value)!="0";}();
#ifdef X64ARM_HOST_SERVICES_RETAINED_FP
    static const bool retained=[] {const auto* value=std::getenv("X64ARM_AOT_SERVICE_FP_PRESERVE");return !value || std::string_view(value)!="0";}();
#endif
    const auto boundary=runtime_compute_boundary(address);
    return enabled && (boundary==3
#ifdef X64ARM_HOST_SERVICES_RETAINED_FP
                       || (retained && boundary==7)
#endif
                       );
}
std::optional<std::uint32_t> WindowsServices::invoke_managed_service(GuestState& state,GuestMemory& memory,
                                                                  const ResidentHostEnvironment& environment) {
    return invoke_boundary(state,memory,&environment);
}
#endif
#ifdef X64ARM_HOST_SERVICES_SCALAR_NATIVE
// Vulkan 高頻命令走核心的常駐純量入口（X64ARM_VULKAN_RESIDENT_SCALAR=0 關閉）：worker 上一般服務要完整離開常駐迴圈、物化客體狀態後
// 才進 resident_parallel_service，每次約百奈秒；純量入口只保存暫存器後直接呼叫 helper。每秒數百萬次描述元更新與繪製命令的程式
//（Detroit: Become Human）這段固定成本比宿主呼叫本身還大。helper 在客體浮點環境執行，這些命令只做整數與指標運算。
namespace {
bool vulkan_resident_scalar_enabled() noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_VULKAN_RESIDENT_SCALAR");return !value || std::string_view(value)!="0";}();
    return enabled;
}
}
bool WindowsServices::vulkan_fast_scalar(ResidentScalarCall& call,GuestMemory& memory) noexcept {
    try{
        if(service_counts_enabled_ || !trace_services_.empty() || !vulkan_worker_ready())return false;
        const auto kind=vulkan_fast_stub_kind(call.entry);
        if(!kind)return false;
        // 核心純量服務框架（resident_abi_arm64.S 的 _x64arm_resident_service_scalar，512 位元組）：值請求在框架 +416，客體 GPR 依
        // RAX、RCX、RDX、RBX、RSP、RBP、RSI、RDI、R8～R15 的順序存在框架 +0。以 RSP 欄位核對版面，不符就交回原路徑。
        const auto* frame=reinterpret_cast<const std::uint64_t*>(reinterpret_cast<const std::uint8_t*>(&call)-416);
        if(frame[4]!=call.stack)return false;
        if(kind==11 && vulkan_ring_wanted(frame[10]))return false;
        // 只讀客體參數並呼叫宿主，不碰執行緒與等待狀態：記為圖形範圍，協調者改同步狀態（事件、換手）時兩邊不必互等。
        const detail::ParallelMappingLock::GraphicsScope scope(detail::ParallelMappingLock::split() && detail::vulkan_graphics_scope_enabled());
        const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
        const auto stack=memory.native_window(GuestAddress{call.stack},1);
        if(!stack.data || stack.after<8)return false;
        if(!vulkan_fast_command(memory,frame[1],frame[2],frame[8],frame[9],kind,static_cast<const std::uint8_t*>(stack.data),stack.after,frame[10]))return false;
        std::uint64_t target=0;std::memcpy(&target,stack.data,8);
        call.integer=0;call.result=0;call.width=0;call.next=target; // 核心以 call.stack+8 作為新 RSP。
        return true;
    }catch(...){return false;}
}
bool WindowsServices::resident_scalar_service(GuestAddress address) const noexcept {
    if(!x86_ && vulkan_resident_scalar_enabled() && vulkan_fast_stub_kind(address.value))return true;
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_AOT_SCALAR_NATIVE");return !value || std::string_view(value)!="0";}();
    if(!enabled || !scalar_math_requested() || runtime_compute_boundary(address)!=3)return false;
    if(!x86_)return true;
    // Win32 只有 SSE2 CRT helper（XMM0／XMM1 進、XMM0 出、EAX 可破壞、4 位元組返回位址）符合核心純量入口；
    // x87 ABI（堆疊參數、ST0 回傳）仍走完整服務。《Tomb Raider》2013 每秒約 14 萬次，原本每次都經協調者往返。
    // X64ARM_X86_SCALAR_NATIVE=0 關閉。
    static const bool win32=[] {const auto* value=std::getenv("X64ARM_X86_SCALAR_NATIVE");return !value || std::string_view(value)!="0";}();
    if(!win32)return false;
    const auto index=(address.value-stub_base_.value-services.size()*16)/16;
    return scalar_math_xmm_abi(runtime_service_descriptors()[index]);
}
bool WindowsServices::invoke_resident_scalar(ResidentScalarCall& call,GuestMemory& memory) noexcept {
    const GuestAddress address{call.entry};
    if(!x86_ && vulkan_fast_stub_kind(address.value))return vulkan_resident_scalar_enabled() && vulkan_fast_scalar(call,memory);
    entry_runtime_profile::Scope duration(entry_runtime_profile::Kind::Service,address.value,
        entry_runtime_profile::enabled()?name(address):std::string_view{});
    if(!resident_scalar_service(address) || !resident_service(address))return false;
    const auto index=(address.value-stub_base_.value-services.size()*16)/16;
    const auto& descriptor=runtime_service_descriptors()[index];
    const auto* operation=scalar_math_operation(descriptor);
    if(!operation)return false;
    const std::shared_lock mapping_guard(detail::parallel_mapping_mutex()); // worker 上寫 errno 也會查區域表。
    return invoke_native_scalar_math(call,memory,*operation,runtime_.errno_cell);
}
#endif
#ifdef X64ARM_HOST_SERVICES_SCALAR_RECIPE
unsigned WindowsServices::resident_scalar_recipe(GuestAddress address) const noexcept {
    // 與純量值服務相同的靜態資格；配方只負責一般值，特殊值仍由核心交回 invoke_resident_scalar。
    if(!x86_ && vulkan_fast_stub_kind(address.value))return 0;
    if(!resident_scalar_service(address) || !resident_service(address))return 0;
    const auto index=(address.value-stub_base_.value-services.size()*16)/16;
    return scalar_math_recipe(runtime_service_descriptors()[index]);
}
#endif
#ifdef X64ARM_HOST_SERVICES_RESIDENT_CONTEXT_SCALAR
bool WindowsServices::resident_context_scalar_service(GuestAddress address) const noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_AOT_WORKER_SCALAR");return !value || std::string_view(value)!="0";}();
    if(!x86_ && vulkan_fast_stub_kind(address.value))return vulkan_resident_scalar_enabled();
    return enabled && resident_scalar_service(address) && resident_service(address);
}
bool WindowsServices::invoke_resident_context_scalar(ResidentScalarCall& call,GuestMemory& memory,
                                                     const ResidentScalarErrors& errors) noexcept {
    const GuestAddress address{call.entry};
    entry_runtime_profile::Scope duration(entry_runtime_profile::Kind::Service,address.value,
        entry_runtime_profile::enabled()?name(address):std::string_view{});
    if(!x86_ && vulkan_fast_stub_kind(address.value))return vulkan_resident_scalar_enabled() && vulkan_fast_scalar(call,memory);
    if(!resident_context_scalar_service(address))return false;
    const auto index=(address.value-stub_base_.value-services.size()*16)/16;
    const auto* operation=scalar_math_operation(runtime_service_descriptors()[index]);
    if(!operation)return false;
    // 讀返回位址的 native_window 會查區域表；協調者可能同時本地完成虛擬記憶體服務而插入／刪除區域，
    // 未持鎖時讀到搬移中的陣列會取得錯誤返回位址（雙人成行渲染執行緒在 truncf 返回時跳到垃圾位址）。
    // 只讀區域表、寫客體的 errno 與輸出指標，不碰執行緒／等待狀態：與 resident_mapping_read 相同記為與狀態無關的讀者，
    // 協調者的狀態寫者（事件、號誌、換手）不必等它，它也不必等狀態寫者（FH6 的 modf 每秒約 7 萬次）。
    const detail::ParallelMappingLock::GraphicsScope scope(detail::ParallelMappingLock::split());
    detail::ParallelMappingLock::note_reader(2);
    const std::shared_lock mapping_guard(detail::parallel_mapping_mutex());
    return invoke_native_context_scalar_math(call,memory,*operation,errors);
}
#endif
#ifdef X64ARM_HOST_SERVICES_SCALAR_ERRORS
namespace {
ResidentScalarErrors scalar_error_cell(GuestMemory& memory,std::uint64_t address,bool x86) noexcept {
    static const bool enabled=[] {
        const auto* range=std::getenv("X64ARM_SCALAR_RANGE_NATIVE");
        const auto* errors=std::getenv("X64ARM_SCALAR_ERRNO_RESIDENT");
        return (!range || std::string_view(range)!="0") && (!errors || std::string_view(errors)!="0");
    }();
    if(!enabled || x86 || !address || !scalar_math_requested())return {};
    // native_pointer 拒絕 COW、程式碼、外部及宿主更新頁；每次發布或客體
    // 重綁都重新借用，不保存跨映射世代或執行緒身分的指標。
    auto* cell=static_cast<std::uint32_t*>(memory.native_pointer(GuestAddress{address},4,permission(Access::Write)));
    return {cell,address,33,34};
}
}
ResidentScalarErrors WindowsServices::resident_scalar_errors(GuestMemory& memory) noexcept {
    return scalar_error_cell(memory,runtime_.errno_cell,x86_);
}
#endif
#ifdef X64ARM_HOST_SERVICES_RESIDENT_CONTEXT_ERRORS
ResidentScalarErrors WindowsServices::resident_context_errors(const GuestState& state,GuestMemory& memory) noexcept {
    const auto thread=threads_.items.find(resident_context_key(state));
    if(thread==threads_.items.end() || thread->second.teb!=state.gs_base)return {};
    return scalar_error_cell(memory,thread->second.errno_cell,x86_);
}
#endif
#ifdef X64ARM_HOST_SERVICES_COORDINATED_SERVICE
namespace {
// 診斷：X64ARM_TRACE_COORDINATED=1 依服務統計協調者收到的 worker 服務請求，分完成與拒絕，每 2^18 次拒絕印出前 24 名。
// provider 的 false 契約保證拒絕時 rip 不變，據此判定結果，不改各返回點。拒絕不一定全停：核心接著試 resident_block_service，
// WaitFor*／Sleep(n) 等必須阻塞的呼叫多半在那裡換手或停駐（結果見 X64ARM_TRACE_BLOCK_SLOT），實際全停數看核心的 parallel_quiesce_*。
// [coordinated_wait] 列出等待家族的拒絕原因，[coordinated_callback] 依框架（continuation、目前目標、框架最後目標）列出客體 callback 返回的來源。
struct CoordinatedTrace {
    struct Entry {std::uint64_t done{},refused{};std::string_view name;};
    enum WaitReason:unsigned {MustBlock,Sleeping,NoAccess,SharedObject,DuplicateHandle,OtherHandle,PendingApc,BadCount,WaitReasons};
    std::mutex mutex;std::unordered_map<std::uint64_t,Entry> counts;std::uint64_t refused{},requests{};
    std::array<std::uint64_t,WaitReasons> wait_reasons{};
    std::map<std::tuple<int,std::uint64_t,std::string_view>,std::uint64_t> callback_returns;
    // 依客體執行緒分列（執行緒 id、服務入口）：分辨關鍵路徑上的執行緒是哪些服務在等協調者。
    std::map<std::pair<std::uint64_t,std::uint64_t>,std::uint64_t> by_thread;
    ~CoordinatedTrace(){dump();}
    void refuse_wait(WaitReason reason){const std::lock_guard lock(mutex);++wait_reasons[reason];}
    void callback_return(int continuation,std::uint64_t target,std::string_view last){const std::lock_guard lock(mutex);++callback_returns[{continuation,target,last}];}
    void record(const WindowsServices& provider,std::uint64_t rip,bool completed,std::uint64_t thread=0){
        const std::lock_guard lock(mutex);auto& entry=counts[rip];if(entry.name.empty())entry.name=provider.name(GuestAddress{rip});
        ++by_thread[{thread,rip}];
        (completed?entry.done:entry.refused)++;
        // 完成的請求也每 2^20 次輸出一次：協調服務多半是完成的（FF XIII 每秒約 18 萬次），只看拒絕次數會等到程序結束才有資料。
        if(!(++requests&((UINT64_C(1)<<20)-1))){dump();return;}
        if(completed || (++refused&((UINT64_C(1)<<18)-1)))return;
        dump();
    }
    void dump(){
        std::vector<std::pair<std::uint64_t,Entry>> items(counts.begin(),counts.end());
        std::sort(items.begin(),items.end(),[](const auto& a,const auto& b){return a.second.done+a.second.refused>b.second.done+b.second.refused;});
        std::fprintf(stderr,"[coordinated] pid=%d refused=%llu\n",static_cast<int>(::getpid()),static_cast<unsigned long long>(refused));
        for(std::size_t i=0;i<items.size() && i<24;++i)
            std::fprintf(stderr,"[coordinated]   done=%llu refused=%llu %.*s\n",static_cast<unsigned long long>(items[i].second.done),
                static_cast<unsigned long long>(items[i].second.refused),static_cast<int>(items[i].second.name.size()),items[i].second.name.data());
        // 另列被拒（改走全停）最多的服務：全停次數是平行模式的主要成本來源。
        std::sort(items.begin(),items.end(),[](const auto& a,const auto& b){return a.second.refused>b.second.refused;});
        for(std::size_t i=0;i<items.size() && i<24 && items[i].second.refused;++i)
            std::fprintf(stderr,"[coordinated_refused]   refused=%llu done=%llu %.*s\n",static_cast<unsigned long long>(items[i].second.refused),
                static_cast<unsigned long long>(items[i].second.done),static_cast<int>(items[i].second.name.size()),items[i].second.name.data());
        std::fprintf(stderr,"[coordinated_wait] must_block=%llu sleep=%llu no_access=%llu shared=%llu duplicate=%llu other_handle=%llu apc=%llu bad_count=%llu\n",
            static_cast<unsigned long long>(wait_reasons[MustBlock]),static_cast<unsigned long long>(wait_reasons[Sleeping]),
            static_cast<unsigned long long>(wait_reasons[NoAccess]),static_cast<unsigned long long>(wait_reasons[SharedObject]),
            static_cast<unsigned long long>(wait_reasons[DuplicateHandle]),static_cast<unsigned long long>(wait_reasons[OtherHandle]),
            static_cast<unsigned long long>(wait_reasons[PendingApc]),static_cast<unsigned long long>(wait_reasons[BadCount]));
        {std::vector<std::pair<std::pair<std::uint64_t,std::uint64_t>,std::uint64_t>> rows(by_thread.begin(),by_thread.end());
            std::sort(rows.begin(),rows.end(),[](const auto& x,const auto& y){return x.second>y.second;});
            std::fprintf(stderr,"[coordinated_time] unix_us=%llu\n",static_cast<unsigned long long>(startup_profile::unix_us()));
            for(std::size_t i=0;i<rows.size() && i<600;++i){const auto found=counts.find(rows[i].first.second);const auto name=found==counts.end()?std::string_view{}:found->second.name;
                std::fprintf(stderr,"[coordinated_thread] thread=%llu count=%llu %.*s\n",static_cast<unsigned long long>(rows[i].first.first),
                    static_cast<unsigned long long>(rows[i].second),static_cast<int>(name.size()),name.data());}}
        std::vector<std::pair<std::tuple<int,std::uint64_t,std::string_view>,std::uint64_t>> sources(callback_returns.begin(),callback_returns.end());
        std::sort(sources.begin(),sources.end(),[](const auto& a,const auto& b){return a.second>b.second;});
        for(std::size_t i=0;i<sources.size() && i<16;++i){
            const auto& [continuation,target,last]=sources[i].first;
            std::fprintf(stderr,"[coordinated_callback] count=%llu continuation=%d target=0x%llx last=%.*s\n",static_cast<unsigned long long>(sources[i].second),
                continuation,static_cast<unsigned long long>(target),static_cast<int>(last.size()),last.data());
        }
    }
};
// 描述表名稱是靜態儲存，程序結束時仍可輸出，不依賴 WindowsServices 物件。
CoordinatedTrace& coordinated_trace(){static CoordinatedTrace value;return value;}
// 協調者本地的一般服務家族：不阻塞、不切換客體、不讀寫 TLS／FLS／例外堆疊，只改程序內表格、參數指向的客體記憶體
// 及呼叫執行緒的 LastError／errno。其他 worker 繼續執行時由協調者以獨占映射鎖完成；provider 要啟動客體回呼
// （無效參數處理常式等）、終止程序或丟出任何例外時，恢復 GuestState 交回全停路徑重做。家族成員的輸出只由輸入
// 決定，拒絕後重做的部分寫入與完整路徑相同。X64ARM_LOCAL_PLAIN_SERVICE=0 關閉。
// D3D12 協調者本地方法：命令清單錄製（List.*，不含 COM 生命週期）、描述元建立與複製、取值型方法，
// 以及不需客體回呼的物件私有資料、配置器 Reset、佇列 GPU 端 Wait。
// 診斷（X64ARM_TRACE_LOCAL_D3D12_MASK=<位元>，預設全開）：依類別把協調者本地 D3D12 方法交回全停路徑，二分平行競爭用。
// 1 取值方法、2 資源建立／釋放、4 PSO／管線庫、8 命令清單／配置器建立釋放、16 SetName／GetPrivateData、32 命令清單錄製（List.*）、
// 64 描述元與描述查詢、128 GetCompletedValue／Queue.Wait／Allocator.Reset、256 駐留／子資源存取／配置查詢、512 Signal／SetEventOnCompletion、1024 Present。
// 診斷（X64ARM_TRACE_D3D12_LIST_FULL=<逗號分隔的方法名>，預設空）：列出的 List 方法在協調者本地與 worker 兩側都改走全停，二分錄製競爭用。
bool d3d12_list_forced_full(std::string_view symbol) noexcept {
    static const std::vector<std::string> names=[] {std::vector<std::string> result;const auto* value=std::getenv("X64ARM_TRACE_D3D12_LIST_FULL");
        if(value){std::string_view text{value};while(!text.empty()){const auto comma=text.find(',');result.emplace_back("List."+std::string(text.substr(0,comma)));if(comma==std::string_view::npos)break;text.remove_prefix(comma+1);}}
        return result;}();
    if(names.empty() || !symbol.starts_with("List."))return false;
    return std::ranges::find(names,symbol)!=names.end();
}
// 交換鏈的即時狀態與既有資源由協調者維護。GetBuffer 只查詢既有緩衝的介面，
// 與 Resource.QueryInterface 一樣原子增加參照。重建、模式變更和銷毀仍由完整服務同步。
// 不包含需呼叫視窗後端、建立輸出物件或配置等待 handle 的方法。
bool d3d12_swap_query(std::string_view symbol) noexcept {
    if(!symbol.starts_with("Swap."))return false;
    const auto member=symbol.substr(5);
    return member=="GetCurrentBackBufferIndex" || member=="GetBuffer" || member=="GetFullscreenState" ||
           member=="GetFrameStatistics" || member=="GetLastPresentCount" || member=="GetHwnd" ||
           member=="GetDesc1" || (member=="GetDesc" && detail::local_query_enabled(16)) || member=="GetSourceSize" || member=="GetBackgroundColor" ||
           member=="GetRotation" || member=="GetMaximumFrameLatency";
}
bool d3d12_local_service_category(std::string_view symbol) noexcept;
bool d3d12_local_service(std::string_view symbol) noexcept {
    if(d3d12_list_forced_full(symbol))return false;
    static const unsigned mask=[] {const auto* value=std::getenv("X64ARM_TRACE_LOCAL_D3D12_MASK");return value?static_cast<unsigned>(std::strtoul(value,nullptr,0)):0x7ffU;}();
    if(mask!=0x7ffU){
        unsigned bit=0;
        if(symbol.ends_with(".QueryInterface") || symbol.ends_with(".GetDevice") || symbol=="Resource.GetHeapProperties" ||
           (d3d12_swap_query(symbol) && symbol!="Swap.GetFrameStatistics" && symbol!="Swap.GetLastPresentCount") ||
           symbol=="Queue.GetDesc")bit=1;
        else if(symbol.starts_with("Device.CreatePlacedResource") || symbol.starts_with("Device.CreateCommittedResource") ||
                symbol.starts_with("Device.CreateReservedResource") || symbol=="Resource.Release")bit=2;
        else if(symbol.ends_with("PipelineState") || symbol.starts_with("PipelineLibrary.Load"))bit=4;
        else if(symbol.starts_with("Device.CreateCommandList") || symbol=="Device.CreateCommandAllocator" || symbol=="List.Release" || symbol=="Allocator.Release")bit=8;
        else if(symbol.ends_with(".SetName") || symbol.ends_with(".GetPrivateData") || symbol.ends_with(".SetPrivateData"))bit=16;
        else if(symbol.starts_with("List."))bit=32;
        else if(symbol=="Fence.GetCompletedValue" || symbol=="Queue.Wait" || symbol=="Allocator.Reset")bit=128;
        else if(symbol=="Queue.Signal" || symbol=="Fence.Signal" || symbol=="Fence.SetEventOnCompletion")bit=512;
        else if(symbol=="Swap.Present" || symbol=="Swap.Present1")bit=1024;
        else if(symbol.starts_with("Device.MakeResident") || symbol=="Device.Evict" || symbol=="Device.SetResidencyPriority" || symbol.ends_with("Subresource") ||
                symbol.starts_with("Device.GetResourceAllocationInfo") || symbol.starts_with("Device.GetCopyableFootprints") || symbol=="Device.CheckFeatureSupport" || symbol=="Device.GetNodeCount" ||
                symbol=="Device.GetResourceTiling")bit=256;
        else bit=64;
        if(!(mask&bit))return false;
    }
    return d3d12_local_service_category(symbol);
}
bool d3d12_local_service_category(std::string_view symbol) noexcept {
    const auto method=[&](std::string_view prefix){return symbol.starts_with(prefix);};
    // 每幀呼叫的取值方法（QueryInterface 只回傳同一物件並加計數，不建立物件）。X64ARM_LOCAL_D3D12_QUERY=0 關閉。
    static const bool local_query=[] {const auto* value=std::getenv("X64ARM_LOCAL_D3D12_QUERY");return !value || std::string_view(value)!="0";}();
    // GetDevice 是 ID3D12DeviceChild 的共用方法，各種物件都相同（只查所屬裝置的介面並加計數；交換鏈回傳命令佇列），整個家族一併本地；
    // worker 版（d3d12_worker_get_device）交回時也落在這裡。原本只有 Resource.GetDevice 在清單內，其餘每次全停。
    // QueryInterface 對每種物件都是同一段：核對介面鏈、加計數、回傳同一指標，同樣整個家族本地。
    if(local_query && (symbol=="Resource.QueryInterface" || (symbol.ends_with(".QueryInterface") && detail::local_query_enabled(16)) || symbol.ends_with(".GetDevice") || symbol=="Resource.GetHeapProperties" ||
       d3d12_swap_query(symbol) || symbol=="Queue.GetDesc"))return true;
    // 每幀的時脈查詢：只讀佇列時脈（頻率為常數、校正值讀宿主時鐘），寫回參數緩衝區；
    // 不建立物件、不等 GPU、不啟動回呼。FH6 標題每幀各呼叫一次，原本每次全體靜止（每秒約 400 次）。同屬 X64ARM_LOCAL_D3D12_QUERY。
    if(local_query && (symbol=="Queue.GetClockCalibration" || symbol=="Queue.GetTimestampFrequency"))return true;
    // 資源建立與資源的最後一次 Release：改動橋接層表格、配置／釋放客體 heap 並映射／撤除零複製頁，在持獨占映射鎖與圖形鎖的
    // 協調者本地完成（映射變更沿用本地 VirtualAlloc 的服務後 MMU 更新），不必全停。電馭判客 Benchmark 每次全停 0.4～0.7 ms，
    // 約占三成全停損失。X64ARM_LOCAL_D3D12_RESOURCE=0 交回全停路徑。
    static const bool local_resource=[] {const auto* value=std::getenv("X64ARM_LOCAL_D3D12_RESOURCE");return !value || std::string_view(value)!="0";}();
    // 同家族的 ABI 變體一併本地：CreatePlacedResource1／2（多初始版面、可轉型格式清單）與 CreateReservedResource／1／2（只建立後端
    // 保留資源與橋接層表格，不配置客體 heap 映射）。FH6 載入畫面每秒約 120 次 CreateReservedResource2、100 次 CreatePlacedResource2，
    // 原本只有無編號的 CreatePlacedResource 在清單內，其餘每次全停（合計約 18 ms／秒牆鐘）。
    if(local_resource && (symbol.starts_with("Device.CreatePlacedResource") || symbol.starts_with("Device.CreateCommittedResource") ||
       symbol.starts_with("Device.CreateReservedResource") || symbol=="Resource.Release"))return true;
    // PSO 建立與管線庫載入（找到名稱時依描述重建 PSO）：翻譯／編譯著色器、建立 Metal 管線、改動橋接層表格與 COM 物件，
    // 不阻塞、不啟動客體回呼，與資源建立相同在持獨占映射鎖與圖形鎖的協調者本地完成，其他 worker 不停。電馭判客
    // Benchmark 每次約 2.3 ms 全停（約 7 次／秒，也是長幀來源）。X64ARM_LOCAL_D3D12_PIPELINE=0 交回全停路徑。
    static const bool local_pipeline=[] {const auto* value=std::getenv("X64ARM_LOCAL_D3D12_PIPELINE");return !value || std::string_view(value)!="0";}();
    if(local_pipeline && (symbol=="Device.CreateGraphicsPipelineState" || symbol=="Device.CreateComputePipelineState" || symbol=="Device.CreatePipelineState" ||
       symbol=="PipelineLibrary.LoadGraphicsPipeline" || symbol=="PipelineLibrary.LoadComputePipeline" || symbol=="PipelineLibrary.LoadPipeline"))return true;
    // 命令清單／配置器的建立與最後一次 Release：與資源建立相同只改橋接層表格並配置／釋放客體 heap，在持獨占映射鎖與圖形鎖的
    // 協調者本地完成。死亡擱淺每個工作各建立並釋放一份命令清單（遊玩中每秒約兩千次），原本每次全停。
    // X64ARM_LOCAL_D3D12_COMMAND_OBJECTS=0 交回全停路徑。
    static const bool local_command_objects=[] {const auto* value=std::getenv("X64ARM_LOCAL_D3D12_COMMAND_OBJECTS");return !value || std::string_view(value)!="0";}();
    if(local_command_objects && (symbol=="Device.CreateCommandList" || symbol=="Device.CreateCommandList1" || symbol=="Device.CreateCommandAllocator" ||
       symbol=="List.Release" || symbol=="Allocator.Release"))return true;
    // 根簽章建立，以及根簽章／PSO／命令簽章／查詢堆積的最後一次 Release：與 PSO、命令清單的建立與釋放相同只改橋接層表格
    //（建立時剖析根簽章位元組碼、建靜態取樣器並配置客體 COM 物件；釋放時移除表格項目與後端物件），不映射記憶體、不阻塞、
    // 不啟動客體回呼，在持獨占映射鎖與圖形鎖的協調者本地完成。FH6 遊玩中工作執行緒每秒約 19 次 CreateRootSignature
    //（每次全停約 280 µs），根簽章與 PSO 的 Release 每秒各約 18 次。X64ARM_LOCAL_D3D12_ROOT_SIGNATURE=0 交回全停路徑。
    static const bool local_root_signature=[] {const auto* value=std::getenv("X64ARM_LOCAL_D3D12_ROOT_SIGNATURE");return !value || std::string_view(value)!="0";}();
    if(local_root_signature && (symbol=="Device.CreateRootSignature" || symbol=="RootSignature.Release" || symbol=="Pipeline.Release" ||
       symbol=="CommandSignature.Release" || symbol=="QueryHeap.Release"))return true;
    if(symbol.ends_with(".QueryInterface") || symbol.ends_with(".AddRef") || symbol.ends_with(".Release"))return false;
    if(symbol.ends_with(".SetName") || symbol.ends_with(".GetPrivateData") || symbol.ends_with(".SetPrivateData"))return true;
    if(symbol.find("PrivateData")!=std::string_view::npos)return false;
    if(method("List."))return true;
    static constexpr std::string_view names[]{
        "Device.CopyDescriptors","Device.CopyDescriptorsSimple","Device.CreateConstantBufferView","Device.CreateShaderResourceView",
        "Device.CreateUnorderedAccessView","Device.CreateRenderTargetView","Device.CreateDepthStencilView","Device.CreateSampler",
        "Device.GetDescriptorHandleIncrementSize","Device.GetResourceAllocationInfo","Device.GetResourceAllocationInfo1","Device.GetResourceAllocationInfo2",
        "Device.GetResourceAllocationInfo3","Device.GetCopyableFootprints","Device.GetCopyableFootprints1","Device.CheckFeatureSupport","Device.GetNodeCount","DescriptorHeap.GetCPUDescriptorHandleForHeapStart","DescriptorHeap.GetGPUDescriptorHandleForHeapStart",
        "DescriptorHeap.GetDesc","Heap.GetDesc","Resource.GetGPUVirtualAddress","Resource.GetDesc","Fence.GetCompletedValue","Allocator.Reset","Queue.Wait",
        // 駐留管理：統一記憶體恆駐留，只核對物件表後回 S_OK（EnqueueMakeResident 會推進 fence、觸發事件，不在此列）。
        //《古墓奇兵：暗影》Benchmark 每秒約 51 次 MakeResident 原本每次全停。worker 版仍由 X64ARM_WORKER_D3D12_RESIDENCY=1 對照。
        "Device.MakeResident","Device.Evict","Device.SetResidencyPriority",
        // CPU 可見堆積的子資源存取：緩衝只在客體記憶體間複製；不透明紋理以 Metal 後端寫入或讀回（讀回會等 GPU），本地路徑一律取圖形鎖。
        // 不建立物件、不切換客體、不啟動回呼。《古墓奇兵：暗影》載入期間約 8.5 萬次 WriteToSubresource 原本每次全停。
        "Resource.WriteToSubresource","Resource.ReadFromSubresource",
        // 分塊資源：GetResourceTiling 只讀橋接層表格並寫回輸出；Update／CopyTileMappings 只改橋接層的磚對映表，GPU 端對映排入提交執行緒
        //（不設在途上限，不等 GPU）或在圖形鎖下直接套用，不改客體映射、不建立物件。FH6 載入畫面每秒約 170 次 GetResourceTiling、
        // 150 次 UpdateTileMappings，原本每次全停（合計約 16 ms／秒牆鐘）。
        "Device.GetResourceTiling","Queue.UpdateTileMappings","Queue.CopyTileMappings"};
    // Queue.Signal、Fence.Signal：只登記或套用 fence 值（設定 fence 事件），不建立物件、不映射記憶體、不等 GPU；事件的等待者由本地路徑
    // 隨即解析（與本地 SetEvent 相同），執行緒池已登錄等待存在時交回全停。電馭判客 Benchmark 後段約 5.7 萬次原本全停。
    // X64ARM_LOCAL_D3D12_SIGNAL=0 關閉。
    static const bool local_signal=[] {const auto* value=std::getenv("X64ARM_LOCAL_D3D12_SIGNAL");return !value || std::string_view(value)!="0";}();
    if(symbol=="Queue.Signal" || symbol=="Fence.Signal")return local_signal;
    // Fence.SetEventOnCompletion：事件非 NULL 時只登記（或已達成時設定）fence 事件，與 Queue.Signal 相同本地完成並隨即解析等待；
    // NULL 事件需停駐呼叫執行緒，由完整排程路徑處理（呼叫端依引數判斷）。死亡擱淺遊玩中每秒約 370 次原本每次全停。
    if(symbol=="Fence.SetEventOnCompletion")return local_signal;
    // Present：有提交執行緒時只排入呈現工作（在途超過 3 幀才等），不必全停；同步模式在圖形鎖下直接呈現。
    // 只讀寫交換鏈與 GUI 視窗表（協調者狀態），不啟動回呼。X64ARM_LOCAL_D3D12_PRESENT=0 交回全停路徑。
    static const bool local_present=[] {const auto* value=std::getenv("X64ARM_LOCAL_D3D12_PRESENT");return !value || std::string_view(value)!="0";}();
    if(symbol=="Swap.Present" || symbol=="Swap.Present1")return local_present;
    return std::find(std::begin(names),std::end(names),symbol)!=std::end(names);
}
// 可在 worker 上直接執行的 D3D12 方法：協調者本地集合中只讀寫橋接層表格、參數指向的客體資料（只讀）及暫存器回傳值者。
// 取值若寫入客體記憶體，需先確認輸出範圍可在 worker 上寫入；需等後端進度或改變 COM 生命週期者交回協調者。
// ExecuteCommandLists 不在此集合（2026-10-26 實測）：改在呼叫端 worker 重播時，重播期間圖形鎖與共用映射鎖長時間被占住，
// 協調者本地服務與全停都要等重播結束，Benchmark 交錯量測沒有改善，且一次遊戲自行中止（exit_code=3）。
bool d3d12_worker_symbol(std::string_view symbol) noexcept {
    if(symbol.starts_with("Swap.") || symbol.ends_with(".QueryInterface") || symbol.ends_with(".AddRef") || symbol.ends_with(".Release"))return false;
    // 命令清單也有 ID3D12Object 私有資料。必須與銷毀、同鍵覆寫及 IUnknown 回呼串行。
    if(symbol.ends_with(".SetName") || symbol.find("PrivateData")!=std::string_view::npos)return false;
    if(symbol.starts_with("List."))return true;
    if(d3d12_worker_residency_service(symbol))return true;
    if(pipeline_shader_prepare::service(symbol))return pipeline_shader_prepare::enabled();
    if(symbol=="Resource.GetDesc" || symbol=="DescriptorHeap.GetDesc")return display_identity::parallel_graphics_descriptions();
    // 堆積屬性與堆積／佇列描述同樣只讀橋接層表格並寫回固定大小的輸出（worker 先核對輸出頁）。X64ARM_WORKER_D3D12_HEAP_QUERY=0 關閉。
    static const bool heap_queries=[] {const auto* value=std::getenv("X64ARM_WORKER_D3D12_HEAP_QUERY");return !value || std::string_view(value)!="0";}();
    if(symbol=="Resource.GetHeapProperties" || symbol=="Heap.GetDesc" || symbol=="Queue.GetDesc")return heap_queries;
    // 複製佈局只依描述計算、分塊資訊只讀橋接層的磚表，兩者只寫回輸出（worker 先核對輸出頁，見 windows_parallel_services.cpp）。
    // FH6 公路每秒約 300＋170 次原本都往返協調者。X64ARM_WORKER_D3D12_LAYOUT=0 關閉。
    static const bool layouts=[] {const auto* value=std::getenv("X64ARM_WORKER_D3D12_LAYOUT");return !value || std::string_view(value)!="0";}();
    if(symbol=="Device.GetCopyableFootprints" || symbol=="Device.GetCopyableFootprints1" || symbol=="Device.GetResourceTiling")return layouts;
    static constexpr std::string_view names[]{
        "Device.CopyDescriptors","Device.CopyDescriptorsSimple","Device.CreateConstantBufferView","Device.CreateShaderResourceView",
        "Device.CreateUnorderedAccessView","Device.CreateRenderTargetView","Device.CreateDepthStencilView","Device.CreateSampler",
        "Device.GetDescriptorHandleIncrementSize","Resource.GetGPUVirtualAddress","Allocator.Reset","Queue.ExecuteCommandLists",
        "DescriptorHeap.GetCPUDescriptorHandleForHeapStart","DescriptorHeap.GetGPUDescriptorHandleForHeapStart","Device.GetResourceAllocationInfo","Fence.GetCompletedValue"};
    return std::find(std::begin(names),std::end(names),symbol)!=std::end(names);
}
// CRT 配置家族：客體常式處理配置區內的區塊（≤64 KiB），交到服務的是大區塊、改大小、查大小與上鎖情形；全部只經
// allocate_heap／free_heap／reallocate_heap 與 aligned_allocations 表，本地契約與 kernel32 Heap* 相同。Geekbench 7 Clang 的
// 雜湊表成長每次都以 _aligned_malloc 取得 >64 KiB 區塊：4 vCPU 一輪約 10.5 萬次原本每次全停。
bool crt_heap_service(std::string_view symbol) noexcept {
    static constexpr std::string_view names[]{"malloc","calloc","realloc","_recalloc","free","_msize",
        "_aligned_malloc","_aligned_realloc","_aligned_recalloc","_aligned_free","_aligned_msize",
        "_aligned_offset_malloc","_aligned_offset_realloc","_aligned_offset_recalloc"};
    return std::find(std::begin(names),std::end(names),symbol)!=std::end(names);
}
// 各版 CRT 的配置描述元家族是該版模組；除錯 CRT 另有檢查流程，不在此列。
bool local_crt_family(std::string_view family) noexcept {
    return family=="crt" || (family!="msvcrtd.dll" && crt_output_format::allocation_provider(family));
}
// x86 協調者本地 CRT 服務的清單（見 resident_coordinated_service 的 x86_local_crt）：配置（各版 CRT 的配置描述元家族是該版模組）、
// 字元／字串大小寫轉換、浮點分解與組合、有界字串複製、時間讀取與寫入緩衝區的格式化。都不啟動回呼、不阻塞；失敗路徑要呼叫
// 處理常式時 start_callbacks 在本地模式拒絕。除錯 CRT 的配置另有檢查流程，不在此列。
bool x86_local_crt_service(const WindowsServiceDescriptor& descriptor) noexcept {
    const auto symbol=descriptor.symbol;
    if(!local_crt_family(descriptor.family))return false;
    if(crt_heap_service(symbol))return true;
    static constexpr std::string_view names[]{
        "tolower","toupper","_tolower","_toupper","towlower","towupper",
        "_strlwr","_strlwr_s","_strupr","_strupr_s","_wcslwr","_wcslwr_s","_wcsupr","_wcsupr_s",
        "frexp","ldexp","modf","_copysign","strncpy","wcsncpy","time","_time64","_time32",
        "sprintf","vsprintf","sprintf_s","vsprintf_s","snprintf","vsnprintf","_snprintf","_vsnprintf","_snprintf_s","_vsnprintf_s",
        "__stdio_common_vsprintf","__stdio_common_vsprintf_s","__stdio_common_vsnprintf_s"};
    return std::find(std::begin(names),std::end(names),symbol)!=std::end(names);
}
bool local_heap_service(std::string_view symbol) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_LOCAL_HEAP");return !value || std::string_view(value)!="0";}();
    return enabled && (symbol=="HeapAlloc" || symbol=="HeapFree" || symbol=="HeapSize" || symbol=="HeapReAlloc");
}
// GDI 區域：只讀寫 gui_.regions 與參數指向的客體記憶體，不啟動回呼、不碰 AppKit；既有 PtInRegion 家族同一 provider。
// DeleteObject 另依 handle 判定（只收區域，見 resident_coordinated_service）：點陣圖可能解除 DIB 映射或銷毀 Metal 表面，留在完整路徑。
// 33 號遠征隊 200 秒各約 1.4 萬次原本每次全停。X64ARM_LOCAL_GDI_REGION=0 關閉。
bool local_gdi_region_enabled() noexcept {
    static const bool enabled=[] {const auto* plain=std::getenv("X64ARM_LOCAL_PLAIN_SERVICE");const auto* value=std::getenv("X64ARM_LOCAL_GDI_REGION");
        return (!plain || std::string_view(plain)!="0") && (!value || std::string_view(value)!="0");}();
    return enabled;
}
bool local_process_query(const WindowsServiceDescriptor& descriptor) noexcept {
    return detail::local_query_enabled(1) && descriptor.family=="kernel32.dll" &&
        (descriptor.symbol=="OpenProcess" || descriptor.symbol=="GetExitCodeProcess" || descriptor.symbol=="GetProcessId");
}
// 唯讀登錄存取與關閉登錄 handle；建立、寫入、刪除、通知與載入 hive 不在此列。
bool local_registry_query(const WindowsServiceDescriptor& descriptor) noexcept {
    if(!detail::local_query_enabled(2) || descriptor.family!="advapi32.dll")return false;
    static constexpr std::string_view names[]{"RegOpenKeyA","RegOpenKeyW","RegOpenKeyExA","RegOpenKeyExW","RegQueryValueA","RegQueryValueW",
        "RegQueryValueExA","RegQueryValueExW","RegGetValueA","RegGetValueW","RegEnumKeyA","RegEnumKeyW","RegEnumKeyExA","RegEnumKeyExW",
        "RegEnumValueA","RegEnumValueW","RegQueryInfoKeyA","RegQueryInfoKeyW","RegCloseKey"};
    return std::find(std::begin(names),std::end(names),descriptor.symbol)!=std::end(names);
}
// 字串比較、對應、分類與地區資料的讀取：輸出只由輸入、ICU 資料與執行緒的地區設定決定。
bool local_locale_query(const WindowsServiceDescriptor& descriptor) noexcept {
    if(!detail::local_query_enabled(4) || descriptor.family!="kernel32.dll")return false;
    static constexpr std::string_view names[]{"CompareStringA","CompareStringW","CompareStringEx","CompareStringOrdinal","LCMapStringA","LCMapStringW","LCMapStringEx",
        "GetStringTypeA","GetStringTypeW","GetStringTypeExA","GetStringTypeExW","FoldStringA","FoldStringW","GetLocaleInfoA","GetLocaleInfoW","GetLocaleInfoEx",
        "GetThreadLocale","GetThreadUILanguage","IsValidLocale","IsValidLocaleName","LocaleNameToLCID","LCIDToLocaleName","ConvertDefaultLocale"};
    return std::find(std::begin(names),std::end(names),descriptor.symbol)!=std::end(names);
}
// 系統版本的比對與查詢、錯誤模式：只讀固定的虛擬版本、KUSER 頁與參數，錯誤模式只改程序或執行緒的欄位。
bool local_version_query(const WindowsServiceDescriptor& descriptor) noexcept {
    if(!detail::local_query_enabled(64) || (descriptor.family!="kernel32.dll" && descriptor.family!="ntdll.dll"))return false;
    static constexpr std::string_view names[]{"VerSetConditionMask","VerifyVersionInfoA","VerifyVersionInfoW","RtlVerifyVersionInfo","GetVersion","GetVersionExA","GetVersionExW",
        "RtlGetVersion","RtlGetNtVersionNumbers","GetErrorMode","SetErrorMode","GetThreadErrorMode","SetThreadErrorMode"};
    return std::find(std::begin(names),std::end(names),descriptor.symbol)!=std::end(names);
}
// 已載入模組的查找與參照計數（見 WindowsServices::reference_loaded_module）。
bool local_module_reference(const WindowsServiceDescriptor& descriptor) noexcept {
    if(!detail::local_query_enabled(128) || descriptor.family!="kernel32.dll")return false;
    static constexpr std::string_view names[]{"LoadLibraryA","LoadLibraryW","LoadLibraryExA","LoadLibraryExW","FreeLibrary","GetModuleHandleA","GetModuleHandleW"};
    return std::find(std::begin(names),std::end(names),descriptor.symbol)!=std::end(names);
}
// 視窗關係、鍵盤配置與 DPI 感知的讀取（SetThreadDpiAwarenessContext 只改執行緒表的欄位）。SystemParametersInfo 依動作判定，見 local_query。
bool local_window_query(const WindowsServiceDescriptor& descriptor) noexcept {
    if(!detail::local_query_enabled(8))return false;
    if(descriptor.family=="shcore.dll")return descriptor.symbol=="GetDpiForMonitor";
    if(descriptor.family!="user32.dll")return false;
    static constexpr std::string_view names[]{"GetKeyboardLayout","GetKeyboardLayoutNameA","GetKeyboardLayoutNameW","GetKeyboardLayoutList","IsWindowUnicode","IsChild","GetThreadDpiAwarenessContext","SetThreadDpiAwarenessContext",
        "GetWindowDpiAwarenessContext","GetAwarenessFromDpiAwarenessContext","GetDpiFromDpiAwarenessContext","AreDpiAwarenessContextsEqual","IsValidDpiAwarenessContext",
        "GetDpiForWindow","GetDpiForSystem","GetSystemMetricsForDpi"};
    return std::find(std::begin(names),std::end(names),descriptor.symbol)!=std::end(names);
}
// SystemParametersInfo 的讀取動作；設定動作會寫入桌面狀態並廣播 WM_SETTINGCHANGE，留在完整路徑。
bool local_system_parameter_read(std::uint32_t action) noexcept {
    if(action>=0x1000)return !(action&1U);
    static constexpr std::uint32_t reads[]{0x01,0x03,0x05,0x0a,0x0e,0x10,0x12,0x16,0x19,0x1b,0x1f,0x26,0x29,0x2b,0x2d,0x30,0x32,0x34,0x36,0x38,0x3a,0x3c,0x3e,
        0x42,0x44,0x46,0x48,0x4a,0x4f,0x50,0x53,0x54,0x56,0x59,0x5c,0x5e,0x5f,0x62,0x64,0x66,0x68,0x6a,0x6c,0x6e,0x70,0x72,0x73};
    return std::find(std::begin(reads),std::end(reads),action)!=std::end(reads);
}
bool plain_local_service(const WindowsServiceDescriptor& descriptor) noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_LOCAL_PLAIN_SERVICE");return !value || std::string_view(value)!="0";}();
    if(!enabled)return false;
    const auto family=descriptor.family;const auto symbol=descriptor.symbol;
    // 純查詢／轉換：只讀參數、程序或 GUI 狀態並寫回參數緩衝區與 LastError，不啟動回呼、不阻塞、不改映射。雙人成行操作中
    // 遊戲執行緒每幀各呼叫數次（WideCharToMultiByte 每秒約 420 次、GlobalMemoryStatusEx 與 GetForegroundWindow 等每幀一次），
    // 原本每次全停 10～215 µs（操作中全停合計少 18%、渲染執行緒少停約 2.8%）。例外一律由 run_plain_local 還原後交回完整路徑。
    // X64ARM_LOCAL_PURE=0 關閉。
    static const bool pure=[] {const auto* value=std::getenv("X64ARM_LOCAL_PURE");return !value || std::string_view(value)!="0";}();
    if(pure){
        if(family=="kernel32.dll" && (symbol=="WideCharToMultiByte" || symbol=="MultiByteToWideChar" || symbol=="GetCurrentProcessId" ||
           symbol=="GetSystemTime" || symbol=="GetLocalTime" || symbol=="GlobalMemoryStatusEx" || symbol=="K32GetProcessMemoryInfo"))return true;
        if(family=="psapi.dll" && symbol=="GetProcessMemoryInfo")return true;
        // 環境變數讀取、亂數與計時器解析度登記：只讀寫本程序的宿主表並寫回參數緩衝區。Steam 商店頁捲動時網頁程序每秒各約 90～200 次，
        // 原本每次全停。X64ARM_LOCAL_SMALL_QUERY=0 關閉。
        static const bool small_query=[] {const auto* value=std::getenv("X64ARM_LOCAL_SMALL_QUERY");return !value || std::string_view(value)!="0";}();
        if(small_query && ((family=="kernel32.dll" && (symbol=="GetEnvironmentVariableW" || symbol=="GetEnvironmentVariableA")) ||
           (family=="bcryptprimitives.dll" && symbol=="ProcessPrng") || (family=="winmm.dll" && (symbol=="timeBeginPeriod" || symbol=="timeEndPeriod"))))return true;
        // GetFocus／GetActiveWindow 與 GetForegroundWindow 同為只讀 GUI 狀態的查詢（Persona 5 Royal 每幀 2 次 GetFocus，全停每次約 4 ms）。
        if(family=="user32.dll" && (symbol=="GetForegroundWindow" || symbol=="GetFocus" || symbol=="GetActiveWindow" || symbol=="GetWindowThreadProcessId" || symbol=="GetSystemMetrics"))return true;
        // 螢幕查詢家族：與 GetSystemMetrics 同為只讀顯示器／視窗狀態並寫回參數緩衝區的查詢（協調者即宿主主執行緒，可直接向原生介面讀取）。
        // FH6 標題每幀各呼叫一次 MonitorFromPoint／GetMonitorInfoW／EnumDisplaySettingsW，原本每次全體靜止。X64ARM_LOCAL_MONITOR_QUERY=0 關閉。
        static const bool monitor_query=[] {const auto* value=std::getenv("X64ARM_LOCAL_MONITOR_QUERY");return !value || std::string_view(value)!="0";}();
        if(monitor_query && family=="user32.dll" && (symbol=="MonitorFromPoint" || symbol=="MonitorFromWindow" || symbol=="MonitorFromRect" ||
           symbol=="GetMonitorInfoW" || symbol=="GetMonitorInfoA" || symbol=="EnumDisplaySettingsW" || symbol=="EnumDisplaySettingsA" ||
           symbol=="EnumDisplaySettingsExW" || symbol=="EnumDisplaySettingsExA"))return true;
        // 堆疊回溯擷取：只讀呼叫者堆疊與模組的 unwind 資料，寫回參數緩衝區；需要動態函式表回呼或遇到記憶體故障時由 run_plain_local 還原後
        // 交回完整路徑。FH6 標題主執行緒每幀一次。X64ARM_LOCAL_STACK_TRACE=0 關閉。
        static const bool stack_trace=[] {const auto* value=std::getenv("X64ARM_LOCAL_STACK_TRACE");return !value || std::string_view(value)!="0";}();
        if(stack_trace && (family=="ntdll.dll" || family=="kernel32.dll") && symbol=="RtlCaptureStackBackTrace")return true;
        // 桌面合成狀態與合成時間查詢：只寫回旗標或錯誤碼。呈現執行緒等待下一次更新時會連續輪詢，原本每次全停。
        // X64ARM_LOCAL_DWM_QUERY=0 關閉。
        static const bool dwm_query=[] {const auto* value=std::getenv("X64ARM_LOCAL_DWM_QUERY");return !value || std::string_view(value)!="0";}();
        if(dwm_query && family=="dwmapi.dll" && (symbol=="DwmGetCompositionTimingInfo" || symbol=="DwmIsCompositionEnabled"))return true;
        // 游標查詢：向原生介面讀位置（協調者即宿主主執行緒）並更新 gui_ 的快取，寫回參數緩衝區。worker 路徑（cursor_info_worker_service）
        // 只在 8 ms 內更新過位置時生效，過期時原本每次全停；仁王遊玩中每幀約 4 次、每次約 240 µs。X64ARM_LOCAL_CURSOR=0 交回全停路徑。
        static const bool cursor=[] {const auto* value=std::getenv("X64ARM_LOCAL_CURSOR");return !value || std::string_view(value)!="0";}();
        // 游標限制範圍與位置同一份狀態；全螢幕或鎖定視角的程式每幀重設一次相同範圍。
        if(cursor && family=="user32.dll" && (symbol=="GetCursorInfo" || symbol=="GetCursorPos" || symbol=="GetPhysicalCursorPos" ||
           symbol=="ClipCursor" || symbol=="GetClipCursor"))return true;
        if(family=="crt" && (symbol=="_difftime64" || symbol=="_difftime32" || symbol=="difftime"))return true;
        // 開機期間的高頻純轉換與查詢：檔案時間換算、字串長度、除錯器旗標、實體記憶體量、目錄搜尋的下一筆（只讀本程序的搜尋快照）、
        // DOS→NT 路徑（輸出緩衝區由程序 heap 配置，與本地 Heap* 同一契約）、映像 RVA 換算與殼層視窗查詢。只讀參數、程序或 GUI 狀態
        // 並寫回參數緩衝區與 LastError，不阻塞、不啟動回呼、不改映射；記憶體故障由 run_plain_local 還原後交回完整路徑。
        // FH6 開機約 4.2 萬次原本每次全停（FileTimeToSystemTime 7.9 千、FindNextFileA 7.1 千、IsDebuggerPresent 5.8 千、
        // RtlDosPathNameToNtPathName_U 5.1 千、SystemTimeToFileTime 4.8 千、_wcslwr_s 4.2 千、lstrlenW 3.6 千）。X64ARM_LOCAL_BOOT_PURE=0 關閉。
        static const bool boot_pure=[] {const auto* value=std::getenv("X64ARM_LOCAL_BOOT_PURE");return !value || std::string_view(value)!="0";}();
        if(boot_pure){
            if(family=="kernel32.dll"){
                static constexpr std::string_view names[]{"FileTimeToSystemTime","SystemTimeToFileTime","CompareFileTime","FileTimeToDosDateTime",
                    "DosDateTimeToFileTime","FileTimeToLocalFileTime","LocalFileTimeToFileTime","lstrlenA","lstrlenW","IsDebuggerPresent",
                    "GetPhysicallyInstalledSystemMemory","FindNextFileA","FindNextFileW"};
                if(std::find(std::begin(names),std::end(names),symbol)!=std::end(names))return true;
            }
            if(family=="ntdll.dll" && (symbol=="RtlDosPathNameToNtPathName_U" || symbol=="RtlDosPathNameToNtPathName_U_WithStatus" ||
               symbol=="RtlGetFullPathName_U" || symbol=="RtlDetermineDosPathNameType_U" || symbol=="RtlIsDosDeviceName_U"))return true;
            if(family=="crt" && (symbol.starts_with("_wcslwr") || symbol.starts_with("_wcsupr") || symbol.starts_with("_strlwr") || symbol.starts_with("_strupr")))return true;
            if(family=="dbghelp.dll" && (symbol=="ImageRvaToVa" || symbol=="ImageRvaToSection" || symbol=="ImageNtHeader"))return true;
            if(family=="user32.dll" && (symbol=="GetShellWindow" || symbol=="GetDesktopWindow"))return true;
        }
        // 目錄搜尋的開始與關閉：FindFirstFile* 列舉宿主目錄（一般磁碟路徑，與 FindNextFile 共用 find_directory 的快照）、寫回 WIN32_FIND_DATA、
        // 配置搜尋 handle 插入本程序的搜尋表；FindClose 只移除搜尋表項目。不阻塞、不啟動回呼、不改映射，handle 配置與本地 CreateEvent 相同。
        // 仁王進場約 2.3 千次 FindFirstFileW 原本每次全停（平均約 340 µs，讀檔期間其他執行緒都停下）。X64ARM_LOCAL_DIRECTORY_SEARCH=0 關閉。
        static const bool directory_search=[] {const auto* value=std::getenv("X64ARM_LOCAL_DIRECTORY_SEARCH");return !value || std::string_view(value)!="0";}();
        if(directory_search && family=="kernel32.dll" && (symbol=="FindFirstFileA" || symbol=="FindFirstFileW" || symbol=="FindFirstFileExA" ||
           symbol=="FindFirstFileExW" || symbol=="FindClose"))return true;
    }
    // 帶輸出指標或 errno 的浮點分解，以及會寫入的 CRT 字串複製／串接：輸出只由輸入決定，errno 由本地流程換成呼叫者的格位。
    // 可在 worker 完成的 strcpy／strncpy 與唯讀字串函式先走 worker 路徑（windows_parallel_services.cpp），COW 或故障才到這裡。
    // 33 號遠征隊 200 秒 strncpy 約 2.4 萬次、modff 約 9 千次原本每次全停。X64ARM_LOCAL_CRT_COMPUTE=0 關閉。
    static const bool crt_compute=[] {const auto* value=std::getenv("X64ARM_LOCAL_CRT_COMPUTE");return !value || std::string_view(value)!="0";}();
    if(crt_compute && family=="crt"){
        // memcpy／memmove／memset：worker 上遇到寫入時複製頁、可執行頁或跨映射範圍時退回這裡，由協調者持獨占映射鎖完成
        //（頁面私有化與 VirtualAlloc 相同在服務後更新原生 MMU），不必全體靜止。死亡擱淺遊玩中每秒數千次（串流資料寫入新提交的
        // 記憶體），原本占協調者拒絕的三分之二。
        static constexpr std::string_view names[]{"modff","frexpf","ldexp","ldexpf","scalbn","scalbnf","fma","fmaf",
            "strcpy","strncpy","strcat","strncat","wcscpy","wcsncpy","wcscat","wcsncat","memcpy","memmove","memset"};
        if(std::find(std::begin(names),std::end(names),symbol)!=std::end(names))return true;
        // CRT 純量數學（asinf、powf…）：一般值已在 worker 以原生路徑或核心配方完成；需要寫 errno（例如 asinf 參數略超出 ±1 的 EDOM）時
        // worker 的錯誤格位不是呼叫者的而退回，這裡由本地流程換成呼叫者的 errno 格位完成，不啟動回呼、不改映射。
        //《古墓奇兵：暗影》中畫質 4 vCPU Benchmark 中段 asinf 每秒約 190 次原本每次全停（平均 113 µs，其他 slot 損失約 6%）。
        // X64ARM_LOCAL_SCALAR_MATH=0 交回全停路徑。
        static const bool local_scalar=[] {const auto* value=std::getenv("X64ARM_LOCAL_SCALAR_MATH");return !value || std::string_view(value)!="0";}();
        if(local_scalar && scalar_math_operation(descriptor))return true;
    }
    // 臨界區段初始化的 CRT 包裝：與下方 kernel32 的 InitializeCriticalSectionEx 共用同一流程。
    if(family=="crt" && symbol=="__vcrt_InitializeCriticalSectionEx")return true;
    // atexit 家族：只把位址推入宿主端的結束回呼表（核對可執行權限），不啟動回呼、不阻塞。FH6 載入期間持續登錄全域解構
    //（片頭後 60 秒約 2500 次原本每次全停）。exit／_cexit 會啟動回呼，留在完整路徑。
    if(family=="crt" && detail::exit_registration(symbol))return true;
    // 執行緒檢查的 NT 服務：保護層以直接 syscall 逐一 NtOpenThread→NtQueryInformationThread→NtClose（FH6 片頭後每秒數百組），
    // syscall 陷阱與返回本來就在協調者本地完成，中間的 NT 服務卻每次結束平行批次。本程序執行緒只讀寫執行緒表與 handle 表；
    // 跨程序目標、登錄 handle 與要經回呼的 handle 種類由 provider 在本地模式拒絕。X64ARM_LOCAL_NT_THREAD=0 關閉。
    static const bool nt_thread=[] {const auto* value=std::getenv("X64ARM_LOCAL_NT_THREAD");return !value || std::string_view(value)!="0";}();
    if(nt_thread && family=="ntdll.dll" && (symbol=="NtOpenThread" || symbol=="NtQueryInformationThread" || symbol=="ZwQueryInformationThread" || symbol=="NtClose"))return true;
    // 程序與檔案的 NT 開啟／查詢：只讀寫檔案表、程序 handle 表與宿主檔案中繼資料，不阻塞、不改映射。開檔只承接一般磁碟檔案，內部的
    // CreateFileW／OpenProcess 在宿主端巢狀完成；裝置、管道、要先建立目錄、要往返其他程序的查詢由 provider 在副作用之前交回完整路徑。
    // FH6 遊玩中每秒約 110 次（NtCreateFile、NtQueryInformationFile、NtOpenProcess、NtQueryInformationProcess）原本每次全體靜止。
    // X64ARM_LOCAL_NT_OPEN=0 關閉。
    static const bool nt_open=[] {const auto* value=std::getenv("X64ARM_LOCAL_NT_OPEN");return !value || std::string_view(value)!="0";}();
    if(nt_open && family=="ntdll.dll" && (symbol=="NtCreateFile" || symbol=="NtOpenFile" || symbol=="NtOpenProcess" ||
       symbol=="NtQueryInformationProcess" || symbol=="ZwQueryInformationProcess"))return true;
    // CRT 配置：客體常式處理配置區內的區塊，交到服務的是大區塊（含改映射）與上鎖情形，與 kernel32 HeapAlloc／HeapFree 共用
    // allocate_heap／free_heap／reallocate_heap，本地契約相同（見 local_heap_service；命中大區塊保留清單時改用狀態寫鎖，見 heap_state_only）。
    // 配置失敗要呼叫 new handler 時 start_callbacks 在本地模式拒絕，由完整路徑重做。FH6 開放世界串流每秒 free／realloc 各約 16 次
    // 原本每次全停。X64ARM_LOCAL_CRT_HEAP=0 關閉。
    static const bool crt_heap=[] {const auto* value=std::getenv("X64ARM_LOCAL_CRT_HEAP");return !value || std::string_view(value)!="0";}();
    if(crt_heap && crt_heap_service(symbol) && local_crt_family(family))return true;
    if(family=="crt"){
        // 數值轉換、浮點分解、亂數，以及寫入緩衝區的格式化（不含寫檔案串流的 printf／fprintf）。
        static constexpr std::string_view names[]{"rand","srand","atof","_wtof","strtod","wcstod","strtof","wcstof",
            "atoi","atol","_atoi64","strtol","strtoul","strtoll","strtoull","_strtoi64","_strtoui64","modf","frexp",
            "sprintf","vsprintf","sprintf_s","vsprintf_s","swprintf_s","vswprintf_s","snprintf","vsnprintf",
            "_snprintf","_vsnprintf","_snwprintf","_vsnwprintf","_snprintf_s","_vsnprintf_s","_snwprintf_s","_vsnwprintf_s",
            "_scprintf","_vscprintf","_scwprintf","_vscwprintf",
            // 時間讀取與安全字串複製：只讀時鐘或寫入參數緩衝區；無效參數要呼叫處理常式時本地模式拒絕，由完整路徑重做
            //（雙人成行遊戲中每秒各約 100～240 次原本每次全停）。
            "time","_time64","_time32","strcpy_s","strncpy_s","strcat_s","strncat_s","wcscpy_s","wcsncpy_s","wcscat_s","wcsncat_s"};
        return symbol.starts_with("__stdio_common_vs") || std::find(std::begin(names),std::end(names),symbol)!=std::end(names);
    }
    // DirectInput 裝置的狀態讀取：與本地 GetAsyncKeyState 相同先抽取宿主輸入（poll_dinput 更新 GUI 鍵盤表、熱鍵與原始輸入，
    // 有通知事件時設為有訊號），再讀裝置物件的取樣值或緩衝資料寫回參數緩衝區；不啟動回呼、不阻塞、不改映射。緩衝資料只在
    // 寫回成功後才移除，本地拒絕交回完整路徑時不會遺失。仁王遊玩中每幀各一次（進場序列各約 1.2 萬次），原本每次全停約
    // 110～190 µs。X64ARM_LOCAL_DINPUT=0 關閉。
    static const bool local_dinput=[] {const auto* value=std::getenv("X64ARM_LOCAL_DINPUT");return !value || std::string_view(value)!="0";}();
    if(local_dinput && family=="internal-dinput" && (symbol=="GetDeviceState" || symbol=="GetDeviceData" || symbol=="Poll"))return true;
    if(family=="user32.dll"){
        // PeekMessage：協調者即宿主主執行緒，可在其他 worker 執行時抽取宿主事件、比對佇列。會啟動回呼的情況
        // （送出訊息、事件 hook、WM_QUEUESYNC 的 CBT hook）在移除任何事件前拒絕（見 dispatch_gui_send 與下方檢查）。
        // 電馭判客強制平行 60 秒有 57 萬次 PeekMessageW 原本每次都全停。X64ARM_LOCAL_PEEK_MESSAGE=0 關閉。
        // 鍵盤／輸入狀態與可見性查詢：與 PeekMessage 相同只抽取宿主事件、讀寫 GUI 狀態表（GetAsyncKeyState 清除「上次以來按過」位元），
        // 不啟動回呼，高頻查詢不必每次全體靜止。X64ARM_LOCAL_INPUT_QUERY=0 關閉。
        // GetKeyState 只讀鍵盤狀態表（Control 遊玩中每秒上千次，原本每次全停）。
        if((symbol=="GetAsyncKeyState" || symbol=="GetKeyState" || symbol=="GetKeyboardState" || symbol=="GetLastInputInfo" || symbol=="IsWindowVisible") && [] {
                const auto* value=std::getenv("X64ARM_LOCAL_INPUT_QUERY");return !value || std::string_view(value)!="0";}())return true;
        // 視窗幾何、命中測試與游標：只讀 GUI 視窗表（SetCursor 另改 gui_.cursor）並寫回參數緩衝區，不抽取事件、不啟動回呼。
        // 用到 AppKit 的只有 NSCursor 與螢幕區域查詢，協調者本來就是完整路徑執行它們的同一條宿主主執行緒。
        // X64ARM_LOCAL_WINDOW_QUERY=0 關閉。
        // 合成輸入與游標定位：只改 GUI 輸入狀態、注入 DirectInput／原始輸入並把訊息排入佇列（與本地 PeekMessage 相同在協調者主執行緒
        // 抽取宿主事件），不直接啟動回呼；需要 hook 回呼時本地模式拒絕，交回完整路徑。《古墓奇兵：暗影》主迴圈每幀各一次 mouse_event／
        // SetCursorPos（游標置中），原本 mouse_event 每次全停約 80 µs。X64ARM_LOCAL_INPUT_INJECT=0 關閉。
        static const bool input_inject=[] {const auto* value=std::getenv("X64ARM_LOCAL_INPUT_INJECT");return !value || std::string_view(value)!="0";}();
        if(input_inject && (symbol=="mouse_event" || symbol=="keybd_event" || symbol=="SendInput" || symbol=="SetCursorPos"))return true;
        // GetMessage 有訊息時與本地 PeekMessage 相同取出返回；佇列空要阻塞時 provider 在本地模式拒絕（尚未取走訊息），交回完整路徑登記
        // GUI 等待。GETMESSAGE／CBT hook 存在時在進入前交回（見 run_plain_local）。TranslateMessage 只把 WM_CHAR 排入佇列。
        //《古墓奇兵：暗影》訊息執行緒每幀各一次，原本每次全停（4 vCPU 約 57 µs）。X64ARM_LOCAL_GET_MESSAGE=0 關閉。
        static const bool get_message=[] {const auto* value=std::getenv("X64ARM_LOCAL_GET_MESSAGE");return !value || std::string_view(value)!="0";}();
        // DispatchMessage 的視窗程序在本地啟動（資格見 local_dispatch_ready），不符合時 provider 在改動狀態前拒絕。
        static const bool dispatch_message=[] {const auto* value=std::getenv("X64ARM_LOCAL_CALLBACK_START");return !value || std::string_view(value)!="0";}();
        if(dispatch_message && (symbol=="DispatchMessageW" || symbol=="DispatchMessageA" || symbol=="CallNextHookEx"))return true;
        if(get_message && (symbol=="GetMessageW" || symbol=="GetMessageA" || symbol=="TranslateMessage" || symbol=="TranslateMessageEx"))return true;
        static const bool window_query=[] {const auto* value=std::getenv("X64ARM_LOCAL_WINDOW_QUERY");return !value || std::string_view(value)!="0";}();
        // 視窗屬性與親代關係的讀取同樣只讀視窗表（其他程序的視窗讀共享視窗狀態）；設定版會啟動樣式回呼，留在完整路徑。
        // 遊戲執行緒讀檔時每秒數百次 GetWindowLongW 原本每次全停。
        if(window_query && (symbol.starts_with("GetWindowLong") || symbol=="GetParent" || symbol=="GetAncestor"))return true;
        if(window_query && (symbol=="GetWindowRect" || symbol=="GetClientRect" || symbol=="ClientToScreen" || symbol=="ScreenToClient" || symbol=="WindowFromPoint" ||
           symbol=="ChildWindowFromPoint" || symbol=="ChildWindowFromPointEx" || symbol=="RealChildWindowFromPoint" || symbol=="SetCursor" || symbol=="GetCursor"))return true;
        return symbol=="GetCursorPos" || symbol=="IsIconic" || symbol=="IsZoomed" || symbol=="IsWindow" || symbol=="IsWindowEnabled" ||
            ((symbol=="PeekMessageW" || symbol=="PeekMessageA") && [] {
                const auto* value=std::getenv("X64ARM_LOCAL_PEEK_MESSAGE");return !value || std::string_view(value)!="0";}());
    }
    if(family=="gdi32.dll")return symbol=="PtInRegion" || symbol=="RectInRegion" || symbol=="GetRgnBox" || (local_gdi_region_enabled() &&
        (symbol=="CreateRectRgn" || symbol=="CreateRectRgnIndirect" || symbol=="SetRectRgn" || symbol=="CombineRgn" || symbol=="OffsetRgn" || symbol=="EqualRgn" || symbol=="GetRegionData"));
    if(family=="kernel32.dll"){
        // SList 的 API 全部經協調者，在獨占映射鎖下序列化；臨界區段初始化只改鎖表與客體結構，Leave 有等待者時
        // provider 自行以 Critical 範圍喚醒（不排程）。Enter 競爭會阻塞，不在此家族。
        // SRW lock／條件變數初始化同樣只核對沒有等待者、寫入客體字組並清除宿主鎖表項目（電馭判客 Benchmark 每秒約 180 次
        // InitializeSRWLock 原本每次全停）；重新初始化等待中的物件等錯誤交回完整路徑回報。X64ARM_LOCAL_SYNC_INIT=0 關閉。
        // Heap*：provider 的客體級距配置以客體狀態頁的鎖（有界自旋）與 worker 上的客體 malloc 常式共存，宿主表格只有
        // 協調者改；增減映射與本地 VirtualAlloc 相同由核心在服務後更新原生 MMU。電馭判客強制平行 60 秒各約 6 萬次
        // 原本每次全停。X64ARM_LOCAL_HEAP=0 關閉。
        // 執行緒優先權：只讀寫目標 GuestThread 的欄位，provider 寫入後不排程；有效優先序只在下次選人（平行集合、單槽換手、時間片輪替）
        // 與等待完成時讀取，與目標是否正在其他 slot 執行無關。宿主 QoS 只看 MMCSS 與程序優先序類別，不受此欄位影響。
        // 無效 handle、存取權與參數錯誤由 provider 回報。X64ARM_LOCAL_THREAD_PRIORITY=0 關閉。
        static const bool thread_priority=[] {const auto* value=std::getenv("X64ARM_LOCAL_THREAD_PRIORITY");return !value || std::string_view(value)!="0";}();
        // 投遞完成封包：只把封包排入埠，隨後在同一把鎖內替等待者完成呼叫（見 run_plain_local 的 posted_port），不排程、不啟動回呼。
        // X64ARM_LOCAL_COMPLETION_POST=0 關閉。
        static const bool completion_post=[] {const auto* value=std::getenv("X64ARM_LOCAL_COMPLETION_POST");return !value || std::string_view(value)!="0";}();
        if(completion_post && symbol=="PostQueuedCompletionStatus")return true;
        // 執行緒週期查詢只讀執行緒表並寫回一個欄位。Chromium 追蹤或統計開啟時每個工作查兩次（捲動 13 秒可達 57 萬次）。
        if(symbol=="QueryThreadCycleTime")return true;
        if(thread_priority && (symbol=="SetThreadPriority" || symbol=="GetThreadPriority" || symbol=="SetThreadPriorityBoost" || symbol=="GetThreadPriorityBoost"))return true;
        // DeleteCriticalSection：核對沒有其他參與者後釋放 debug 區塊、清客體結構與鎖表項目，與初始化同為表格操作；有他人持有或等待時
        // provider 丟出診斷，本地流程還原後由完整路徑回報（loader lock 同樣交回）。33 號遠征隊 200 秒約 6.2 萬次原本每次全停。
        // X64ARM_LOCAL_CS_DELETE=0 關閉。
        static const bool cs_delete=[] {const auto* value=std::getenv("X64ARM_LOCAL_CS_DELETE");return !value || std::string_view(value)!="0";}();
        if(cs_delete && symbol=="DeleteCriticalSection")return true;
        // 有等待者的喚醒：SRW 釋放（字組 bit1）、條件變數與位址等待的 Wake*。provider 只以 CAS 改客體字組、把等待者標成已通知，
        // 並以 resolve_thread_waits 替它們取得鎖、完成呼叫後改回可執行（停駐的 slot 由核心在回覆後喚醒），不排程、不啟動回呼，
        // 與本地 LeaveCriticalSection／SetEvent 相同。原本每次都全停：2026-11-08 微基準 4 vCPU 的 SRW 獨占競爭 3 秒內約 50 萬次、
        // 條件變數佇列約 49 萬次。等待解析會把鎖直接交給被喚醒者，它不在 vCPU 上時形成鎖護送；《古墓奇兵：暗影》2 vCPU 開關對照偏負，
        // 預設關閉，X64ARM_LOCAL_SYNC_WAKE=1 開啟。
        // 管線的非阻塞偷看：只讀管線佇列（自帶跨程序鎖）並寫回參數，不消耗資料、不阻塞、不啟動回呼。《古墓奇兵：暗影》主迴圈每幀一次，
        // 原本每次全停（4 vCPU 每次約 93～195 µs）。X64ARM_LOCAL_PIPE_PEEK=0 關閉。
        static const bool pipe_peek=[] {const auto* value=std::getenv("X64ARM_LOCAL_PIPE_PEEK");return !value || std::string_view(value)!="0";}();
        if(pipe_peek && symbol=="PeekNamedPipe")return true;
        // X64ARM_LOCAL_SYNC_WAKE=1 全部開啟；=<位元遮罩> 個別開啟：2 SRW 釋放、4 WakeConditionVariable、8 WakeAllConditionVariable、16 WakeByAddress*。
        static const unsigned sync_wake=[] {const auto* value=std::getenv("X64ARM_LOCAL_SYNC_WAKE");
            const unsigned parsed=value?static_cast<unsigned>(std::strtoul(value,nullptr,0)):0U;return parsed==1U?30U:parsed;}();
        if(sync_wake && (((sync_wake&2U) && (symbol=="ReleaseSRWLockExclusive" || symbol=="ReleaseSRWLockShared")) || ((sync_wake&4U) && symbol=="WakeConditionVariable") ||
           ((sync_wake&8U) && symbol=="WakeAllConditionVariable") || ((sync_wake&16U) && (symbol=="WakeByAddressSingle" || symbol=="WakeByAddressAll"))))return true;
        // 位址等待停駐開啟時（X64ARM_RESIDENT_PARK_ADDRESS=1）喚醒同樣本地完成：沒有鎖所有權要交接，不形成護送；被喚醒者停駐在 slot 上，
        // 由核心在回覆後續跑。
        if(detail::resident_address_parking() && (symbol=="WakeByAddressSingle" || symbol=="WakeByAddressAll"))return true;
        // SRW 不交接（預設開啟，X64ARM_PARALLEL_SRW_RETRY=0 恢復交接）時，釋放只把最早的等待者改回可執行、不替它取得，沒有護送：SRW 釋放預設本地完成，
        // 被喚醒者由核心在回覆後交給停駐 slot（wake_parked）或單 slot 搶占。條件變數與位址等待的 Wake* 仍須 X64ARM_LOCAL_SYNC_WAKE=1。
        // X64ARM_LOCAL_SRW_WAKE=0 關閉。
        static const bool srw_wake=[] {
            const auto* retry=std::getenv("X64ARM_PARALLEL_SRW_RETRY");const auto* value=std::getenv("X64ARM_LOCAL_SRW_WAKE");
            return (!retry || std::string_view(retry)!="0") && (!value || std::string_view(value)!="0");}();
        if(srw_wake && (symbol=="ReleaseSRWLockExclusive" || symbol=="ReleaseSRWLockShared"))return true;
        return symbol=="InterlockedFlushSList" || symbol=="InterlockedPushEntrySList" || symbol=="InterlockedPopEntrySList" ||
            symbol=="QueryDepthSList" || symbol=="InitializeSListHead" || symbol=="InitializeCriticalSection" ||
            symbol=="InitializeCriticalSectionAndSpinCount" || symbol=="InitializeCriticalSectionEx" ||
            symbol=="SetCriticalSectionSpinCount" || symbol=="LeaveCriticalSection" ||
            ((symbol=="InitializeSRWLock" || symbol=="InitializeConditionVariable") && [] {
                const auto* value=std::getenv("X64ARM_LOCAL_SYNC_INIT");return !value || std::string_view(value)!="0";}()) ||
            local_heap_service(symbol);
    }
    // Winsock 的事件列舉與純轉換：WSAEnumNetworkEvents 讀取 socket 監看狀態、寫入結果並重設事件物件（不喚醒等待者），
    // 位元組序轉換與 WSAGetLastError 只讀參數或執行緒錯誤碼。雙人成行遊戲中網路執行緒每秒約 640 次原本每次全停（約 33 ms／秒）。
    // WSACreateEvent 只配置 handle 並插入本程序的等待物件表，與未具名的 CreateEvent 相同。
    // X64ARM_LOCAL_WINSOCK=0 關閉。
    if(family=="ws2_32.dll")return (symbol=="WSAEnumNetworkEvents" || symbol=="WSAGetLastError" || symbol=="ntohs" || symbol=="htons" ||
        symbol=="ntohl" || symbol=="htonl" || symbol=="WSAHtonl" || symbol=="WSAHtons" || symbol=="WSANtohl" || symbol=="WSANtohs" || symbol=="__WSAFDIsSet" ||
        symbol=="WSACreateEvent") && [] {const auto* value=std::getenv("X64ARM_LOCAL_WINSOCK");return !value || std::string_view(value)!="0";}();
    // SetupAPI 的裝置列舉查詢：只讀寫程序內 devnode 表、裝置資訊集合與參數指向的客體記憶體（GetClassDevs 另同步唯讀登錄快取與宿主
    // 裝置，USB 拓撲在鎖外預抽），不阻塞、不啟動回呼；安裝、寫入與通知類函式不在此列。集合走訪已不重新盤點（見 invoke_device_configuration）。
    //《古墓奇兵：暗影》中畫質 4 vCPU 第三段手把輪詢每 7 秒約 500 次原本每次全停（其他 slot 損失約 250 ms）。X64ARM_LOCAL_SETUPAPI=0 關閉。
    if(family=="setupapi.dll"){
        static const bool local_setupapi=[] {const auto* value=std::getenv("X64ARM_LOCAL_SETUPAPI");return !value || std::string_view(value)!="0";}();
        return local_setupapi && (symbol=="SetupDiGetClassDevsW" || symbol=="SetupDiGetClassDevsA" || symbol=="SetupDiEnumDeviceInterfaces" ||
            symbol=="SetupDiGetDeviceInterfaceDetailW" || symbol=="SetupDiGetDeviceInterfaceDetailA" || symbol=="SetupDiEnumDeviceInfo" ||
            symbol=="SetupDiDestroyDeviceInfoList" || symbol=="SetupDiGetDeviceRegistryPropertyW" || symbol=="SetupDiGetDeviceRegistryPropertyA" ||
            symbol=="SetupDiGetDeviceInstanceIdW" || symbol=="SetupDiGetDeviceInstanceIdA");
    }
    // XInputGetState／GetStateEx（#100）：在協調者（宿主主執行緒）輪詢輸入後端、更新手把 slot 並寫回 16 位元組狀態，
    // 不啟動回呼、不阻塞、不改映射。Control 遊玩中每幀數次，原本每次全停。X64ARM_LOCAL_XINPUT=0 關閉。
    // 能力與電量查詢走同一輪詢流程，只寫回參數緩衝區。
    if(family.starts_with("xinput"))return (symbol=="XInputGetState" || symbol=="#100" || symbol=="XInputGetCapabilities" || symbol=="#108" || symbol=="XInputGetBatteryInformation") && [] {
        const auto* value=std::getenv("X64ARM_LOCAL_XINPUT");return !value || std::string_view(value)!="0";}();
    // CoCreateGuid／UuidCreate：只把宿主亂數寫入 16 位元組並設定版本與變體位元（死亡擱淺載入期間約 5.5 萬次原本每次全停）。
    if(family=="ole32.dll")return symbol=="CoCreateGuid";
    if(family=="rpcrt4.dll")return symbol=="UuidCreate";
    // RtlGenRandom 家族：只把宿主亂數寫入參數緩衝區並設定 LastError 或狀態碼（電馭判客每秒約 160 次原本每次全停）。
    // 演算法 handle 表由 invoke_crypto 的遞迴鎖保護，亂數池只有協調者會動。Geekbench Text Processing 每條執行緒約 24 次 BCryptGenRandom。
    // X64ARM_LOCAL_RANDOM=0 只保留 SystemFunction036。
    if(family=="advapi32.dll" || family=="bcrypt.dll"){
        if(symbol=="SystemFunction036")return family=="advapi32.dll";
        static const bool local_random=[] {const auto* value=std::getenv("X64ARM_LOCAL_RANDOM");return !value || std::string_view(value)!="0";}();
        return local_random && (family=="bcrypt.dll"?symbol=="BCryptGenRandom":symbol=="CryptGenRandom");
    }
    // MSVCP 的純讀取時鐘：只讀宿主單調時鐘與固定頻率。
    if(family=="msvcp140.dll")return symbol=="_Query_perf_counter" || symbol=="_Query_perf_frequency" || symbol=="_Xtime_get_ticks";
    // WASAPI 緩衝方法：只改串流狀態與 PCM 佇列；ReleaseBuffer 可能觸發串流事件，完成後由呼叫端本地喚醒等待者。
    if(family=="internal-wasapi")
        return symbol=="A_GetCurrentPadding" || symbol=="A_GetBufferSize" || symbol=="R_GetBuffer" || symbol=="R_ReleaseBuffer" ||
            // 音訊時鐘：只讀串流位置、混音取樣率與固定特性。
            symbol=="C_GetPosition" || symbol=="C_GetFrequency" || symbol=="C_GetCharacteristics" ||
            // 空間音效的週期更新：Begin／End 與物件的取緩衝、位置、音量、結束只改空間串流狀態與 PCM 佇列（持串流 PCM 鎖），
            // EndUpdating 的串流通知與 ReleaseBuffer 同一契約；物件啟用（配置客體堆積）留在完整路徑。FH6 片頭後音訊執行緒
            // 每秒約 530 次 SO_GetBuffer 原本每次全停（60 秒內其他 slot 損失約 11.5 秒）。
            symbol=="SS_BeginUpdatingAudioObjects" || symbol=="SS_EndUpdatingAudioObjects" || symbol=="SS_GetAvailableDynamicObjectCount" ||
            symbol=="SO_GetBuffer" || symbol=="SO_SetEndOfStream" || symbol=="SO_IsActive" || symbol=="SO_GetAudioObjectType" ||
            symbol=="SO_SetPosition" || symbol=="SO_SetVolume";
    // 內建 XAudio 的 SubmitSourceBuffer：只把封包複製進語音圖（自帶鎖）並重新發布控制狀態，不啟動回呼；Work／Render／Complete 與所有
    // provider 都在協調者執行，彼此仍是序列。待辦的音訊工作只排進佇列，由下一次完整排程派送。X64ARM_LOCAL_XAUDIO_SUBMIT=0 關閉。
    if(family=="internal-xaudio")return symbol=="SubmitSourceBuffer" && [] {
        const auto* value=std::getenv("X64ARM_LOCAL_XAUDIO_SUBMIT");return !value || std::string_view(value)!="0";}();
    return false;
}
}
#ifdef X64ARM_HOST_SERVICES_RESIDENT_INPLACE
// 協調者閒置時 worker 可就地完成的協調服務（核心先取得協調權，再呼叫 resident_coordinated_service）。只列不碰宿主主執行緒
//（AppKit、視窗、訊息、手把）、不以等待或讓出為主、通常會本地完成的家族；其餘交信箱。D3D11 的協調流程會等命令串流排空並以
// 執行緒區域旗標分辨協調者，暫不列入。x86 與 x64 共用同一份名單。
static bool inplace_service_symbol(std::string_view family,std::string_view symbol) noexcept {
    // 只登錄位址，取得協調權後可由原 worker 直接完成。實際清理與回呼仍依原排程進入。
    if(family=="crt" && detail::exit_registration(symbol)){
        const auto* setting=std::getenv("X64ARM_CRT_EXIT_INPLACE");
        return !setting || std::string_view(setting)!="0";
    }
    // 虛擬記憶體：客體 JIT 與串流載入會連續呼叫數百次，每次交信箱的往返等待遠大於工作本身。只列作用於本程序的入口
    //（Ex 版本可指定其他程序，會等待對方回覆）；改到已轉譯程式碼時仍由核心決定延後撤銷或交回一致邊界。
    // X64ARM_RESIDENT_INPLACE_MEMORY=0 恢復交信箱（對照用）。
    static constexpr std::string_view virtual_memory[]{"VirtualAlloc","VirtualFree","VirtualProtect","VirtualQuery",
        "NtAllocateVirtualMemory","ZwAllocateVirtualMemory","NtFreeVirtualMemory","ZwFreeVirtualMemory","NtProtectVirtualMemory","ZwProtectVirtualMemory"};
    if(std::find(std::begin(virtual_memory),std::end(virtual_memory),symbol)!=std::end(virtual_memory)){
        const auto* setting=std::getenv("X64ARM_RESIDENT_INPLACE_MEMORY");
        return !setting || std::string_view(setting)!="0";
    }
    // 管線、根簽章與狀態物件的建立會解析著色器、呼叫 Metal 編譯，堆疊用量與時間都大（worker 堆疊只有 512 KiB），而且每秒只有幾次，留給協調者。
    if(family=="internal-d3d12"){
        if(symbol.find("PipelineState")!=std::string_view::npos && symbol.starts_with("Device."))return false;
        if(symbol=="Device.CreateRootSignature" || symbol=="Device.CreateStateObject" || symbol=="Device.AddToStateObject" || symbol.starts_with("PipelineLibrary.") || symbol.starts_with("Library."))return false;
        return !symbol.starts_with("Swap.") || d3d12_swap_query(symbol);
    }
    // 空間音訊與串流物件：緩衝指標、位置與更新邊界；PCM 自有互斥鎖。
    if(family=="internal-wasapi")return symbol.starts_with("SO_") || symbol.starts_with("SS_") || symbol.starts_with("R_") || symbol=="C_GetCurrentPadding";
    static constexpr std::string_view system[]{
        "CloseHandle","SetEvent","ResetEvent","CreateEventA","CreateEventW","CreateEventExA","CreateEventExW",
        "CreateSemaphoreA","CreateSemaphoreW","CreateSemaphoreExA","CreateSemaphoreExW","ReleaseSemaphore","CreateMutexA","CreateMutexW","CreateMutexExA","CreateMutexExW","ReleaseMutex",
        "OpenThread","OpenEventA","OpenEventW","GetExitCodeThread","GetThreadPriority","SetThreadPriority",
        "HeapAlloc","HeapFree","HeapReAlloc","HeapSize","LeaveCriticalSection","InitializeCriticalSection","InitializeCriticalSectionAndSpinCount","InitializeCriticalSectionEx","DeleteCriticalSection",
        "InitializeSRWLock","ReleaseSRWLockExclusive","ReleaseSRWLockShared","WakeConditionVariable","WakeAllConditionVariable","WakeByAddressSingle","WakeByAddressAll",
        "SetFilePointerEx","GetFileSizeEx","ReadFile",
        "WideCharToMultiByte","MultiByteToWideChar","GetSystemTime","GetLocalTime","SystemTimeToFileTime","FileTimeToSystemTime","IsDebuggerPresent","GetPhysicallyInstalledSystemMemory","GlobalMemoryStatusEx","K32GetProcessMemoryInfo",
        "memcpy","memmove","memset",
        "NtOpenThread","ZwOpenThread","NtOpenProcess","ZwOpenProcess","NtClose","ZwClose","NtQueryInformationThread","ZwQueryInformationThread","NtQueryInformationProcess","ZwQueryInformationProcess",
        "NtQueryVirtualMemory","ZwQueryVirtualMemory","NtQueryInformationFile","ZwQueryInformationFile","NtSetEvent","ZwSetEvent","NtResetEvent","ZwResetEvent","NtCreateEvent","ZwCreateEvent",
        "NtCreateSemaphore","ZwCreateSemaphore","NtReleaseSemaphore","ZwReleaseSemaphore","NtReleaseMutant","ZwReleaseMutant"};
    return std::find(std::begin(system),std::end(system),symbol)!=std::end(system);
}
bool WindowsServices::resident_inplace_service(GuestAddress address) const noexcept {
    const auto begin=stub_base_.value;
    if(address.value<begin || ((address.value-begin)&15U))return false;
    const auto index=(address.value-begin)/16;const auto table=runtime_service_descriptors();
    if(index>=services.size()+table.size())return false;
    // 描述表固定：依索引一次建表（每次協調服務出口都查）。
    static const std::vector<bool> allowed=[] {
        const auto descriptors=runtime_service_descriptors();std::vector<bool> result(services.size()+descriptors.size());
        for(std::size_t i=0;i<services.size();++i)result[i]=inplace_service_symbol("kernel32.dll",services[i].name);
        for(std::size_t i=0;i<descriptors.size();++i){
            const auto& item=descriptors[i];
            // 介面方法與系統 API 同名時（internal-*）不套用系統名單。
            const bool interface=item.family.starts_with("internal-") && !item.family.starts_with("internal-nt") && !item.family.starts_with("internal-native");
            result[services.size()+i]=(!interface || item.family=="internal-d3d12" || item.family=="internal-wasapi") && inplace_service_symbol(item.family,item.symbol);
        }
        return result;
    }();
    return allowed[index];
}
#endif
bool WindowsServices::resident_coordinated_service(GuestState& state,GuestMemory& memory) {
    idle_cost::Lap cost("resident","coordinated_service");
    // 協調者持獨占映射鎖做本地工作時，首次取用的程式來源頁（回溯、例外派送要解碼客體指令）不可在鎖內停止 worker：
    // worker 可能正在服務入口等這把鎖的共用端，停止要求永遠等不到。實例：Steam webhelper 本地完成 RtlCaptureStackBackTrace 時，
    // 協調者停在 ensure_code_source 的 quiesce、worker 在 lock_shared 自旋，程序從此不再處理跨程序請求（FH6 每次查詢都逾時 5 秒）。
    // 巢狀程式來源 scope 把「需要武裝」改成拒絕本地完成，交回完整路徑先全停再武裝；每頁只發生一次。
    // 回呼丟 CodeSourceOwnerRequired：核心只讓這個型別原樣穿出（其他例外會把程式來源永久標成失敗），武裝前也尚未改任何狀態。
    // 只用在 catch(...) 會還原狀態並交回完整路徑的區段（例外若穿出本函式，核心可能當成服務失敗重拋）。
    // worker 借用協調權就地呼叫時，這條宿主執行緒不是程式來源 owner，建立 scope 會被拒絕；沒有 scope 時記憶體層對未武裝的來源
    // 直接丟 CodeSourceOwnerRequired，結果相同，因此記住後不再重試。
    struct LocalCodeSources {
        std::optional<GuestMemory::CodeSourceScope> scope;
        explicit LocalCodeSources(const GuestMemory& target){
            static thread_local bool foreign=false;
            if(foreign)return;
            try{scope.emplace(target,[](void*){throw CodeSourceOwnerRequired("協調者持映射鎖時不武裝程式來源，交回完整路徑");},nullptr);}
            catch(const CodeSourceOwnerRequired&){foreign=true;}
        }
    };
    detail::peek_idle_invalidate(); // 協調者本地服務可能送出訊息或改 GUI 狀態
    struct CountLocal {
        bool enabled;std::uint64_t key;std::chrono::steady_clock::time_point start;
        ~CountLocal(){if(!enabled)return;auto& item=coordinated_local_counts()[key];++item[0];
            item[1]+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count());}
    } count_local{service_counts_enabled_,state.pending_cpu_trap?(UINT64_C(0xf000000000000000)|state.pending_cpu_trap):state.rip.value,
        service_counts_enabled_?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{}};
    // 診斷（X64ARM_TRACE_API_RING）：協調者本地服務（含直接 syscall 的陷阱續行）也記入 API 環，結束傾印標為 c:；交回完整路徑時會再記一次。
    if(detail::api_ring_enabled())detail::api_ring_record(state.reg(Gpr::Rsp),state.rip.value|(1ULL<<62),state.reg(Gpr::Rcx),
        state.pending_cpu_trap && static_cast<std::uint32_t>(state.pending_cpu_trap)!=cpu_system_call_trap?state.pending_cpu_trap:state.reg(Gpr::Rdx));
    if(!state.pending_cpu_trap)trace_event_operation('C',x86_?0:state.reg(Gpr::Rcx),resident_context_key(state),state.rip.value);
    // 協調服務代表客體已恢復（全停之後的命令串流暫停可以解除）；串流失敗時走全停，由完整服務邊界重新拋出。
    if(d3d11_stream_){d3d11_stream_resume();if(d3d11_stream_failed())return false;}
    static const bool debug_park=std::getenv("X64ARM_DEBUG_PARK")!=nullptr; // 暫時診斷：偵測執行目前執行緒的過期副本
    if(debug_park){
        const auto key=resident_context_key(state);const auto found=threads_.items.find(key);
        if(found!=threads_.items.end() && &found->second.context==&state && key==threads_.current)
            std::fprintf(stderr,"[debug_park] 協調服務在目前執行緒的執行緒表副本上執行 key=%llu rip=0x%llx rsp=0x%llx parked=%d status=%d\n",
                static_cast<unsigned long long>(key),static_cast<unsigned long long>(state.rip.value),static_cast<unsigned long long>(state.reg(Gpr::Rsp)),
                resident_current_parked_?1:0,static_cast<int>(found->second.status));
        if(found!=threads_.items.end() && found->second.status!=ThreadStatus::Runnable)
            std::fprintf(stderr,"[debug_park] 協調服務的客體不是 runnable key=%llu rip=0x%llx status=%d current=%llu\n",
                static_cast<unsigned long long>(key),static_cast<unsigned long long>(state.rip.value),static_cast<int>(found->second.status),
                static_cast<unsigned long long>(threads_.current));
    }
    static const bool trace=std::getenv("X64ARM_TRACE_COORDINATED")!=nullptr;
    static const std::uint64_t stall_threshold=[] {const auto* value=std::getenv("X64ARM_TRACE_COORDINATED_STALLS");
        return value?static_cast<std::uint64_t>(std::strtoull(value,nullptr,10))*1000000U:UINT64_C(0);}();
    struct Trace {
        const WindowsServices& self;const GuestState& state;std::uint64_t rip;
        std::uint64_t thread;
        std::chrono::steady_clock::time_point start;
        // 回呼返回：進入時記下框架的續行種類、剛返回的回呼與最後一項回呼，結束時依是否完成分開統計（拒絕者續行種類加 1000）。
        int continuation=-1;std::uint64_t target=0;std::string_view last{};
        ~Trace(){
            if(trace && continuation>=0)coordinated_trace().callback_return(continuation+(state.rip.value!=rip?0:1000),target,last);
            if(stall_threshold){const auto elapsed=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count();
                if(elapsed>=0 && static_cast<std::uint64_t>(elapsed)>=stall_threshold){const auto symbol=self.name(GuestAddress{rip});
                    std::fprintf(stderr,"slow_service pid=%llu thread=%llu rip=0x%llx duration_us=%lld end_unix_us=%llu name=coordinated:%.*s\n",
                        static_cast<unsigned long long>(self.process_id()),static_cast<unsigned long long>(thread),static_cast<unsigned long long>(rip),
                        static_cast<long long>(elapsed/1000),static_cast<unsigned long long>(startup_profile::unix_us()),static_cast<int>(symbol.size()),symbol.data());}}
            if(trace)coordinated_trace().record(self,rip,state.rip.value!=rip,thread);
        }
    } trace_scope{*this,state,state.rip.value,(stall_threshold || trace)?resident_context_key(state):0,
        stall_threshold?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{}};
    if(trace && state.rip==callback_return_){
        const auto key=resident_context_key(state);const auto thread=threads_.items.find(key);
        if(thread!=threads_.items.end()){
            // 目前客體的框架在 runtime_.callbacks（schedule 換出時才存回 GuestThread）。
            const auto& frames=key==threads_.current?runtime_.callbacks:thread->second.callbacks;
            if(!frames.empty()){
                const auto& frame=frames.back();
                trace_scope.continuation=static_cast<int>(frame.continuation);
                trace_scope.target=frame.index<frame.callbacks.size()?frame.callbacks[frame.index].target:0;
                trace_scope.last=frame.callbacks.empty()?std::string_view{}:name(GuestAddress{frame.callbacks.back().target});
            }
        }
    }
    if(!runtime_.host_clock || !trace_services_.empty() || startup_profile::enabled() ||
       runtime_.forced_exit_code() || debugger_stopped())return false;
    // CFG 分派是控制流程邊界，不是 OS 呼叫：只核對目標、不改 LastError／權杖／GUI／IO，也不切換執行緒，
    // 可在其他 worker 繼續執行時由協調者完成（renderer 每輪數萬次，是 worker 完整服務出口的大宗）。
    // 診斷：X64ARM_LOCAL_CFG_SERVICE=0／X64ARM_LOCAL_MAPPING_SERVICE=0 分別讓 CFG 分派、虛擬記憶體家族改走全停路徑。
    static const bool local_cfg=[] {const auto* value=std::getenv("X64ARM_LOCAL_CFG_SERVICE");return !value || std::string_view(value)!="0";}();
    static const bool local_mapping=[] {const auto* value=std::getenv("X64ARM_LOCAL_MAPPING_SERVICE");return !value || std::string_view(value)!="0";}();
    if(!x86_ && (state.rip.value==callback_return_.value+0x60 || state.rip.value==callback_return_.value+0x70)){
        if(!local_cfg)return false;
        // 暫借目前執行緒身分與還原都須在鎖內；worker 依此選取活體 TLS／FLS。
        const std::unique_lock mapping_guard(detail::parallel_mapping_mutex());
        const auto key=resident_context_key(state);const auto thread=threads_.items.find(key);
        if(thread==threads_.items.end() || thread->second.teb!=state.gs_base)return false;
        const auto previous=threads_.current;
        struct RestoreCurrent {WindowsServices& self;std::uint64_t previous;~RestoreCurrent(){self.threads_.current=previous;}} restore_current{*this,previous};
        threads_.current=key;resident_service_requests_.erase(key);
        refresh_guard_table(memory);
        const auto result=invoke_service(state,memory);
        if(result)throw std::logic_error("CFG 分派服務意外終止客體");
        refresh_guard_table(memory);
        return true;
    }
    // CPU 陷阱與例外框架（x64）：核心把 worker 停在無本體入口的無效指令／syscall 轉成待處理陷阱後交來，以及之後的
    // KiUserExceptionDispatcher、例外處理常式返回（Continuation::Exception）與 NT 系統呼叫返回。這幾步只改這條執行緒的
    // 例外堆疊、回呼框架、系統呼叫框架、TEB 欄位與它自己的堆疊／例外區，不換執行緒、不改映射；比照 XAudio 回呼鏈借用執行緒身分，
    // 在獨占映射鎖下完成，其他 worker 不停。原本每一步都全停：例外微基準 4 vCPU＋3 條運算執行緒每次例外約 85 µs（單獨約 3 µs），
    // 保護層以刻意的無效指令＋VEH 與 syscall 驅動的程式（FH6）因此慢到觸發自身的時序檢查。終止程序、例外或拒絕時把 GuestState、
    // 例外堆疊與回呼框架整份還原，交回原本的全停流程重做。X64ARM_LOCAL_CPU_TRAPS=0 關閉。
    static const bool local_cpu_traps=[] {const auto* value=std::getenv("X64ARM_LOCAL_CPU_TRAPS");return !value || std::string_view(value)!="0";}();
    // KiUserExceptionDispatcher 的位址在 ntdll 載入後固定；第一次用到時查匯出表並快取（每個宿主程序一個客體程序）。
    static std::atomic<std::uint64_t> exception_dispatcher{0};
    const auto dispatcher_entry=[&]()->std::uint64_t{
        if(const auto known=exception_dispatcher.load(std::memory_order_relaxed))return known;
        const auto module=runtime_.modules.find("ntdll.dll");if(module==runtime_.modules.end())return 0;
        const auto* image=module_image(module->second);if(!image)return 0;
        const auto name=image->export_names.find("KiUserExceptionDispatcher");if(name==image->export_names.end())return 0;
        const auto entry=image->base+image->export_ordinals.at(name->second);
        exception_dispatcher.store(entry,std::memory_order_relaxed);return entry;
    };
    // 匯出樁先呼叫可寫的準備回呼，再以尾端 jmp [rip+disp32]（entry+26，版面見 windows_modules.cpp）轉入宿主服務樁；
    // 客體執行樁後到達的是服務樁，RSP 仍等於派送時的 CONTEXT。服務樁位址固定，第一次讀出並以服務名稱核對後快取。
    static std::atomic<std::uint64_t> exception_service{};
    const auto dispatcher_service=[&]()->std::uint64_t{
        if(const auto known=exception_service.load(std::memory_order_relaxed))return known;
        const auto entry=dispatcher_entry();if(!entry)return 0;
        try{
            const GuestAddress target{detail::vectored_fast::dispatcher_jump_target(memory,entry)};
            if(!target.value || !handles(target) || !name(target).ends_with("KiUserExceptionDispatcher"))return 0;
            exception_service.store(target.value,std::memory_order_relaxed);return target.value;
        }catch(const MemoryFault&){return 0;}
    };
    // NtContinue／NtContinueEx（處理常式以指定 CONTEXT 續行；保護層的 VEH 處理常式與直接 syscall 樁都這樣結束例外）：
    // 續行只改這條執行緒的狀態（restore_user_context：跨過的回呼與例外派送、系統呼叫框架、自己的堆疊），與上述例外框架同樣借用身分本地完成。
    // 只收跨過的回呼全是例外派送框架者（其他回呼的 discard 會碰 GUI、堆積、fiber 等共用狀態），否則照舊交回完整路徑。X64ARM_LOCAL_NT_CONTINUE=0 關閉。
    static const bool local_continue=[] {const auto* value=std::getenv("X64ARM_LOCAL_NT_CONTINUE");return !value || std::string_view(value)!="0";}();
    const WindowsServiceDescriptor* continue_stub=nullptr;
    if(!x86_ && local_cpu_traps && local_continue && !state.pending_cpu_trap)
        if(const auto* stub=detail::runtime_stub_descriptor(stub_base_,state.rip);stub && (stub->symbol=="NtContinue" || stub->symbol=="NtContinueEx"))continue_stub=stub;
    if(!x86_ && local_cpu_traps && (state.pending_cpu_trap || state.rip==callback_return_ || state.rip.value==callback_return_.value+0xe0 ||
       state.rip.value==dispatcher_entry() || state.rip.value==dispatcher_service() || continue_stub)){
        const auto key=resident_context_key(state);
        const auto found=threads_.items.find(key);
        const bool trap=state.pending_cpu_trap!=0;
        const auto trap_code=static_cast<std::uint32_t>(state.pending_cpu_trap);
        const bool system_call=trap && trap_code==cpu_system_call_trap;
        // 只收無效指令（#UD）與 syscall：其他陷阱（斷點、整數除法、軟體中斷）維持原本流程。
        const bool eligible_trap=trap && (system_call || trap_code==0xc000001dU);
        if(found!=threads_.items.end() && found->second.teb==state.gs_base && !debugger_attached() && (eligible_trap || !trap)){
            const bool current=key==threads_.current;
            const auto& exceptions=current?exceptions_.stack:found->second.exceptions;
            const auto& frames=current?runtime_.callbacks:found->second.callbacks;
            bool exception_landing=!trap && !exceptions.empty() && exceptions.back().native_stack==state.reg(Gpr::Rsp) &&
                (exceptions.back().native_entry==state.rip.value || state.rip.value==dispatcher_service());
            // worker 本地轉入被攔截的派送器（vectored_fast::enter_dispatcher）後，攔截程式轉回原派送器的落地：框架在客體堆疊、
            // 沒有對應的宿主派送，finish_user_exception_entry 依框架開始派送（與客體自行轉入相同）。
            if(!trap && !exception_landing && state.rip.value==dispatcher_service())
                try{exception_landing=detail::vectored_fast::user_frame_at(memory,state.reg(Gpr::Rsp));}catch(const MemoryFault&){exception_landing=false;}
            const bool exception_return=!trap && state.rip==callback_return_ && !frames.empty() && frames.back().continuation==Continuation::Exception;
            const bool system_return=!trap && state.rip.value==callback_return_.value+0xe0 && !found->second.system_calls.empty();
            bool nt_continue=false;
            if(continue_stub && !trap)try{
                // CONTEXT.Rsp（x64 偏移 0x98）決定續行會跨過哪些回呼框架。
                if(const auto context=state.reg(Gpr::Rcx)){
                    const auto restored_rsp=memory.load(GuestAddress{context+0x98},64);nt_continue=true;
                    for(auto it=frames.rbegin();it!=frames.rend() && restored_rsp>callback_stack::entry(*it,false);++it)
                        if(it->continuation!=Continuation::Exception && it->continuation!=Continuation::ContinueException){nt_continue=false;break;}
                }
            }catch(const MemoryFault&){nt_continue=false;}
            if(eligible_trap || exception_landing || exception_return || system_return || nt_continue){
                const std::unique_lock mapping_guard(detail::parallel_mapping_mutex());
                struct Borrow {
                    WindowsServices& self;GuestThread* thread;std::uint64_t current;std::uint32_t error;
                    void swap() noexcept {std::swap(self.runtime_.callbacks,thread->callbacks);std::swap(self.runtime_.sorts,thread->sorts);std::swap(self.exceptions_.stack,thread->exceptions);}
                    ~Borrow(){if(thread){swap();self.threads_.current=current;}self.last_error_=error;}
                } borrow{*this,current?nullptr:&found->second,threads_.current,last_error_};
                if(borrow.thread){borrow.swap();threads_.current=key;}
                const GuestAddress error_slot{state.gs_base+X64ARM_TLS_X64_ERROR_OFFSET};
                const auto entry_error=static_cast<std::uint32_t>(memory.load(error_slot,32));last_error_=entry_error;
                const auto entry_state=state;const auto saved_callbacks=runtime_.callbacks;const auto saved_exceptions=exceptions_.stack;
                const auto saved_calls=found->second.system_calls;
                const auto rollback=[&]{state=entry_state;runtime_.callbacks=saved_callbacks;exceptions_.stack=saved_exceptions;found->second.system_calls=saved_calls;};
                bool completed=false;
                try{
                    const LocalCodeSources sources{memory};
                    if(eligible_trap){
                        state.pending_cpu_trap=0;
                        completed=system_call?dispatch_system_call(state,memory,SystemCallEntry::Syscall):
                            dispatch_cpu_trap(state,memory,trap_code,static_cast<unsigned>(entry_state.pending_cpu_trap>>32));
                        // 例外已派送到 KiUserExceptionDispatcher：匯出樁仍是原始版面、準備回呼為 0 時，執行它只等於 CLD 後跳到落地服務，
                        // 直接在同一次服務完成落地（找處理常式並啟動回呼），每次例外少一次協調者往返（保護層以 #UD＋VEH 驅動控制流程）。
                        // 樁被改寫（攔截）、回呼已設定或落地失敗時退回陷阱後的狀態，客體照常執行匯出樁。X64ARM_LOCAL_EXCEPTION_LANDING_FOLD=0 關閉。
                        static const bool fold_landing=[] {const auto* value=std::getenv("X64ARM_LOCAL_EXCEPTION_LANDING_FOLD");return !value || std::string_view(value)!="0";}();
                        if(completed && !system_call && fold_landing && state.rip.value==dispatcher_entry() && !exceptions_.stack.empty() &&
                           exceptions_.stack.back().native_stack==state.reg(Gpr::Rsp)){
                            const auto service=dispatcher_service();
                            bool ready=false;
                            try{ready=service && detail::vectored_fast::dispatcher_pristine(memory,state.rip.value,service);}catch(const MemoryFault&){ready=false;}
                            if(ready){
                                const auto trapped=state;const auto trapped_callbacks=runtime_.callbacks;const auto trapped_exceptions=exceptions_.stack;
                                state.rflags&=~UINT64_C(0x400);state.rip.value=service;state.tsc+=5;
                                bool landed=false;
                                try{landed=!finish_user_exception_entry(state,memory);}catch(...){landed=false;}
                                if(landed){++state.tsc;state.rep_compare={};}
                                else{state=trapped;runtime_.callbacks=trapped_callbacks;exceptions_.stack=trapped_exceptions;}
                            }
                        }
                    }else{
                        const auto result=nt_continue?invoke_nt_continuation(state,memory,*continue_stub):system_return?finish_system_call(state,memory):
                            exception_return?resume_callback(state,memory):finish_user_exception_entry(state,memory);
                        completed=!result;
                    }
                }catch(...){completed=false;}
                if(!completed){rollback();return false;}
                if(last_error_!=entry_error)memory.store(error_slot,32,last_error_);
                resident_service_requests_.erase(key);
                if(!trap){++state.tsc;state.rep_compare={};}
                return true;
            }
        }
    }
    // 內建 XAudio 的一輪混音：Work → 客體回呼 → Render → … → Complete，每一步都要回協調者（33 號遠征隊每幀約 20 次），原本都全停。
    // 這串框架只碰這條執行緒的回呼框架與 XAudio 自己的狀態，獨占映射鎖下其他 worker 的服務不會同時進行，可以不停其他客體。
    // 只收框架最後一項是內建 XAudio 工作的 Return 框架，其他回呼（視窗程序、排序、例外）仍走全停。X64ARM_LOCAL_XAUDIO_CHAIN=0 關閉。
    static const bool local_xaudio_chain=[] {const auto* value=std::getenv("X64ARM_LOCAL_XAUDIO_CHAIN");return !value || std::string_view(value)!="0";}();
    // x86 客體同樣適用（TEB 在 fs_base）：FINAL FANTASY XIII（32 位元、XAudio 2.7）每幀約 185 次回呼返回原本全部全停，
    // 主執行緒每幀被停約 20 ms。X64ARM_AUDIO_LOCAL_CHAIN_X86=0 只讓 x86 恢復全停（對照用）。
    static const bool local_xaudio_chain_x86=[] {const auto* value=std::getenv("X64ARM_AUDIO_LOCAL_CHAIN_X86");return !value || std::string_view(value)!="0";}();
    // CRT 靜態初始化（_initterm／_initterm_e）逐一呼叫表格中的函式，每個函式返回都經 callback 返回樁；續行只讀下一筆表格並進入下一個
    // 函式（或結束框架、回到 _initterm 的呼叫端），同樣只碰這條執行緒的回呼框架。FH6 保護層與遊戲本體約 4.6 萬個初始化函式，閒置階段
    // 的全停約 85% 來自這裡。X64ARM_LOCAL_INITTERM=0 關閉（恢復全停，對照用）。
    static const bool local_initterm=[] {const auto* value=std::getenv("X64ARM_LOCAL_INITTERM");return !value || std::string_view(value)!="0";}();
    // 執行緒附加與分離通知：每條執行緒起跑與結束時依序呼叫各模組的 TLS 回呼與 DllMain，每個返回同樣只推進這條執行緒的框架
    // （loader lock 由框架持有，沿用同一擁有者）。Geekbench Text Processing 每輪 12 條執行緒、各約 14 次返回原本每次全停。
    // X64ARM_LOCAL_THREAD_NOTIFY=0 關閉。
    static const bool local_thread_notify=[] {const auto* value=std::getenv("X64ARM_LOCAL_THREAD_NOTIFY");return !value || std::string_view(value)!="0";}();
    const bool xaudio_chain=local_xaudio_chain && (!x86_ || local_xaudio_chain_x86);
    // 一般回呼的最後一次返回（視窗程序經 DispatchMessage、列舉與通知回呼、取出訊息後的 GETMESSAGE hook）：只彈出這條執行緒的框架、還原
    // 原呼叫端的狀態並寫回傳值，不排程、不發訊、不動其他執行緒看得到的表格。帶 shell 資料、背景清除範圍、loader lock 或 hook 暫存區的
    // 框架仍走完整路徑。X64ARM_LOCAL_SIMPLE_RETURN=0 關閉。
    static const bool local_simple_return=[] {const auto* value=std::getenv("X64ARM_LOCAL_SIMPLE_RETURN");return !value || std::string_view(value)!="0";}();
    // ReadFile／WriteFile 轉呼叫被改寫的 ntdll 入口後返回：收尾只讀 IOSB、寫回筆數與 LastError、歸還暫存，同步要求未完成時再呼叫一次等待；
    // 都只碰這條執行緒。保護層改寫 ntdll 的遊戲每次讀寫原本各全停兩次（啟動與返回）。X64ARM_LOCAL_NATIVE_FILE_IO=0 關閉。
    static const bool local_native_file_io=[] {const auto* value=std::getenv("X64ARM_LOCAL_NATIVE_FILE_IO");return !value || std::string_view(value)!="0";}();
    const auto native_file_return=[&](const CallbackFrame& frame,std::uint64_t thread) {
        return local_native_file_io && !x86_ && frame.continuation==Continuation::NestedResult && frame.value && frame.index+1==frame.callbacks.size() &&
            !frame.gui_erase_window && frame.shell_deliveries.empty() && !frame.loader_notification_lock && !frame.unwind_target &&
            service_callback::pending_kind(this,thread,frame.value)=="invoke_native_file_io";
    };
    const auto simple_return_frame=[](const CallbackFrame& frame) noexcept {
        if(frame.index+1!=frame.callbacks.size() || frame.gui_erase_window || !frame.shell_deliveries.empty() || frame.loader_notification_lock || frame.unwind_target)return false;
        if(frame.continuation==Continuation::Return || frame.continuation==Continuation::ReturnCallback)return true;
        return frame.continuation==Continuation::GuiHook && frame.hook.scratch.empty() && !frame.hook.cbt_source &&
            (frame.hook.continuation==Continuation::ReturnCallback || (frame.hook.continuation==Continuation::GuiRetrievedMessage && !(frame.hook.value&2U)));
    };
    if(xaudio_chain || ((local_initterm || !x86_) && state.rip==callback_return_)){
        const auto chain_teb=x86_?state.fs_base:state.gs_base;
        const bool chain_return=state.rip==callback_return_;
        const auto* chain_stub=chain_return?nullptr:detail::runtime_stub_descriptor(stub_base_,state.rip);
        // 語音建立／銷毀／效果鏈與客體 XAPO 的初始化步驟（XapoStep）同樣只碰 XAudio 狀態與這條執行緒的回呼框架：效果鏈含客體 XAPO 時
        // 服務在返回前啟動 QueryInterface／GetRegistrationProperties／LockForProcess 回呼（框架最後一項是 XapoStep），回呼返回也由上面的
        // 框架判定本地完成。仁王遊玩中每幀約 4 次 SetEffectChain（客體 XAPO）與 5 次 CreateSourceVoice／DestroyVoice，原本各自全停
        // 約 200～270 µs，連同初始化回呼與 XapoStep。X64ARM_LOCAL_XAUDIO_VOICES=0 只讓這幾個入口恢復全停。
        static const bool local_xaudio_voices=[] {const auto* value=std::getenv("X64ARM_LOCAL_XAUDIO_VOICES");return !value || std::string_view(value)!="0";}();
        const auto chain_symbol=xaudio_chain && chain_stub && chain_stub->family=="internal-xaudio"?chain_stub->symbol:std::string_view{};
        // 執行緒池與已登錄等待的工作執行緒開始派送：把登錄標成執行中並進入第一個回呼，只碰等待表與這條執行緒的框架。返回由
        // resident_registered_return 換手或停駐。
        const bool pool_dispatch=chain_stub && chain_stub->family=="internal-threadpool" && chain_stub->symbol=="WaitDispatch";
        // 語音與來源語音的方法（音量、矩陣、濾波、效果參數、Start／Stop、送出與清除緩衝、狀態查詢）、CommitChanges 與 AddRef：只改語音圖與
        // 發布的語音狀態，客體 XAPO 的參數轉送才啟動回呼（與 SetEffectChain 相同由本地框架承接）。worker 版（xaudio_worker_symbol）在混音持鎖時
        // 交回協調者，原本每次都全停：仁王進場約 3.9 千次 SetOutputMatrix、2.5 千次 SetEffectParameters、1.2 千次 GetEffectParameters、
        // 1 千次 Start。引擎層級的建立、StartEngine／StopEngine 與回呼註冊不在此列。X64ARM_LOCAL_XAUDIO_METHODS=0 關閉。
        static const bool local_xaudio_methods=[] {const auto* value=std::getenv("X64ARM_LOCAL_XAUDIO_METHODS");return !value || std::string_view(value)!="0";}();
        const auto xaudio_voice_method=[](std::string_view symbol) noexcept {
            constexpr std::string_view names[]{"GetVoiceDetails","SetOutputVoices","EnableEffect","DisableEffect","GetEffectState","SetEffectParameters",
                "GetEffectParameters","SetFilterParameters","GetFilterParameters","SetOutputFilterParameters","GetOutputFilterParameters","SetVolume","GetVolume",
                "SetChannelVolumes","GetChannelVolumes","SetOutputMatrix","GetOutputMatrix","GetOutputMatrix20","Start","Stop","SubmitSourceBuffer",
                "FlushSourceBuffers","Discontinuity","ExitLoop","GetState27","GetState28","SetFrequencyRatio","GetFrequencyRatio","SetSourceSampleRate",
                "CommitChanges","AddRef"};
            return std::find(std::begin(names),std::end(names),symbol)!=std::end(names);
        };
        // XapoCollect（每個量子收集客體 XAPO 的 Process 輸出接回語音圖）只讀各效果的 scratch 輸出、寫入語音圖的區塊緩衝，與 Render 同類；
        // 它排在 Work 框架的 Process 回呼之後，原本每個音訊量子（約每秒 100 次）都全停一次，也常擋住單槽搶占的計畫（仁王）。
        // X64ARM_LOCAL_XAPO_COLLECT=0 恢復全停（對照）。
        static const bool local_xapo_collect=[] {const auto* value=std::getenv("X64ARM_LOCAL_XAPO_COLLECT");return !value || std::string_view(value)!="0";}();
        if(chain_return || pool_dispatch || chain_symbol=="Work" || chain_symbol=="Render" || chain_symbol=="Complete" || (local_xapo_collect && chain_symbol=="XapoCollect") ||
           (local_xaudio_voices && (chain_symbol=="CreateSourceVoice" || chain_symbol=="DestroyVoice" || chain_symbol=="SetEffectChain" || chain_symbol=="XapoStep")) ||
           (local_xaudio_methods && xaudio_voice_method(chain_symbol))){
            const std::unique_lock mapping_guard(detail::parallel_mapping_mutex());
            const auto key=resident_context_key(state);const auto found=threads_.items.find(key);
            if(found==threads_.items.end() || found->second.teb!=chain_teb)return false;
            if(pool_dispatch){
                const auto registration=local_registered_wait(key);
                if(registration==registered_waits_.end())return false;
                const auto& wait=registration->second;
                if(!wait.ready || wait.active || (!wait.callback && wait.callback_batch.empty()))return false;
                if(const GuestAddress target{wait.callback_batch.empty()?wait.callback:wait.callback_batch.front().target};!handles(target)){
                    try{memory.check(target,1,Access::Execute);}
                    catch(const MemoryFault&){return false;}
                }
            }
            const auto& frames=key==threads_.current?runtime_.callbacks:found->second.callbacks;
            bool native_return=false;
            if(chain_return){
                if(frames.empty() || frames.back().callbacks.empty())return false;
                const auto continuation=frames.back().continuation;
                if(continuation==Continuation::InitTerm || continuation==Continuation::InitTermE){if(!local_initterm)return false;}
                else if(continuation==Continuation::CrtExit){
                    // 與註冊共用映射寫鎖。僅銜接下一個普通回呼，最後一次必須回完整服務。
                    const auto depth=key==threads_.current?exceptions_.stack.size():found->second.exceptions.size();
                    if(!detail::reusable_exit_frame(runtime_,frames.back(),x86_,depth))return false;
                    const auto target=GuestAddress{detail::exit_chain_table(runtime_,frames.back().value).back()};
                    if(!handles(target)){
                        try{memory.check(target,1,Access::Execute);}
                        catch(const MemoryFault&){return false;}
                    }
                }
                else if(local_thread_notify && (continuation==Continuation::Startup || continuation==Continuation::ThreadExit) &&
                        frames.back().loader_notification_lock && frames.back().index+1<frames.back().callbacks.size() &&
                        !frames.back().gui_erase_window && frames.back().shell_deliveries.empty()){
                    // 只銜接下一個通知；最後一項要釋放 loader lock 並起跑或結束執行緒，回完整服務。
                    if(const GuestAddress target{frames.back().callbacks[frames.back().index+1].target};!handles(target)){
                        try{memory.check(target,1,Access::Execute);}
                        catch(const MemoryFault&){return false;}
                    }
                }
                else if(local_simple_return && simple_return_frame(frames.back())){}
                else if(native_file_return(frames.back(),key))native_return=true;
                else{
                    const auto* last=!xaudio_chain || continuation!=Continuation::Return?nullptr:
                        detail::runtime_stub_descriptor(stub_base_,GuestAddress{frames.back().callbacks.back().target});
                    // 最後一次返回後回到等待的登錄項目由 resident_registered_return 換手，不是全停。
                    if(!last || last->family!="internal-xaudio"){if(continuation!=Continuation::RegisteredWait)trace_local_refusal("callback-return","continuation",0,static_cast<unsigned>(continuation));return false;}
                }
            }
            // 目前客體的框架、排序與例外狀態在 runtime_／exceptions_（schedule 換出時才存回執行緒表）：借用期間換入這條執行緒的份。
            struct Borrow {
                WindowsServices& self;GuestThread* thread;std::uint64_t current;std::uint32_t error;
                void swap() noexcept {std::swap(self.runtime_.callbacks,thread->callbacks);std::swap(self.runtime_.sorts,thread->sorts);std::swap(self.exceptions_.stack,thread->exceptions);}
                ~Borrow(){if(thread){swap();self.threads_.current=current;self.last_error_=error;}}
            } borrow{*this,key==threads_.current?nullptr:&found->second,threads_.current,last_error_};
            if(borrow.thread){borrow.swap();threads_.current=key;}
            resident_service_requests_.erase(key);
            // 檔案讀寫的收尾會設定 LastError：與完整入口相同，先載入這條執行緒的值、完成後寫回 TEB；結果就緒時接著完成原 API，少回協調者一次。
            const GuestAddress native_error{chain_teb+X64ARM_TLS_X64_ERROR_OFFSET};
            if(native_return)last_error_=static_cast<std::uint32_t>(memory.load(native_error,32));
            const auto slot_processor=state.processor_id;const auto slot_tsc=state.tsc;
            auto result=chain_return?resume_callback(state,memory):pool_dispatch?invoke_registered_wait(state,memory,*chain_stub):invoke_xaudio(state,memory,*chain_stub);
            // 返回時還原的是進入回呼當時的狀態；這條執行緒期間可能已換過 slot，處理器編號以目前的 slot 為準，計數器不倒退。
            state.processor_id=slot_processor;state.tsc=std::max(state.tsc,slot_tsc);
            if(native_return && !result){
                if(service_callback::completed(this,key,"invoke_native_file_io",state))result=invoke_service(state,memory);
                memory.store(native_error,32,last_error_);
            }
            if(result)throw std::logic_error("協調者本地回呼鏈意外終止客體");
            return true;
        }
    }
    // 協調者本地一般服務的共用流程：呼叫者暫為目前執行緒（LastError／errno 依其 TEB 與格位），本地模式下 provider
    // 要啟動回呼時改丟 LocalServiceRefused；拒絕、例外或終止程序一律還原 GuestState 交回完整路徑重做。
    // 只查詢／建立執行緒 handle 的 NT 服務（保護層的輪詢：開啟執行緒 → 查詢 → 關閉，遊玩中每秒數千次）只改 handle 表、讀執行緒表，
    // 寫入限於呼叫者給的輸出與自己的堆疊／TEB，不配置、不釋放、不改保護：輸出不在寫入時複製頁時改取狀態寫鎖，圖形範圍的讀者
    //（worker 上的 D3D12 錄製方法）不必等它排空。關閉檔案、區段、程序、完成埠、權杖等可能釋放最後一個參考而動到映射，維持完整寫鎖；
    // 未具名的本程序事件／號誌的建立與關閉、執行緒 handle 的關閉，以及 NtClose 被掛勾時 CloseHandle 的尾跳，只改宿主端表格與自己的堆疊，
    // 同樣取狀態寫鎖（見 close_state_only 與 run_plain_local 的 state_only）。
    // X64ARM_LOCAL_PLAIN_STATE_WRITER=0 恢復一律完整寫鎖（對照用）。
    static const bool plain_state_writer=[] {const auto* value=std::getenv("X64ARM_LOCAL_PLAIN_STATE_WRITER");return !value || std::string_view(value)!="0";}();
    const auto close_state_only=[&](std::uint64_t handle) noexcept -> bool {
        if(!plain_state_writer || x86_ || files_.contains(handle))return false;
        if(const auto object=runtime_.wait_objects.find(handle);object!=runtime_.wait_objects.end())
            return (object->second.kind==WaitObject::Kind::Event || object->second.kind==WaitObject::Kind::Semaphore) && !object->second.shared_event && object->second.name.empty();
        return runtime_.process_thread_handles.contains(handle);
    };
    const auto plain_state_only=[&](std::string_view symbol,std::string_view family) noexcept -> bool {
        if(!plain_state_writer || x86_ || family!="ntdll.dll")return false;
        const auto shared_page=[&](std::uint64_t pointer,std::uint64_t size) noexcept -> bool {
            if(!pointer || !size)return false;
            if(size-1>UINT64_MAX-pointer)return true;
            const auto end=(pointer+size-1)&~UINT64_C(0xfff);
            for(auto page=pointer&~UINT64_C(0xfff);;page+=0x1000){
                if(memory.is_copy_on_write(GuestAddress{page}))return true;
                if(page==end)return false;
            }
        };
        if(symbol=="NtOpenThread" || symbol=="ZwOpenThread")return !shared_page(state.reg(Gpr::Rcx),8);
        if(symbol=="NtClose" || symbol=="ZwClose")return close_state_only(state.reg(Gpr::Rcx));
        if(symbol=="NtQueryInformationThread" || symbol=="ZwQueryInformationThread"){
            const auto length=state.reg(Gpr::R9)&UINT64_C(0xffffffff);
            if(length>0x10000)return false;
            std::uint64_t returned=0;
            try{returned=memory.load(GuestAddress{state.reg(Gpr::Rsp)+0x28},64);}catch(...){return false;}
            return !shared_page(state.reg(Gpr::R8),length) && !shared_page(returned,4);
        }
        return false;
    };
    // 大區塊 HeapAlloc／HeapFree 的狀態寫鎖預檢：FH6 串流時每秒約 800 次 >64 KiB 的 process heap 配置／釋放（同尺寸反覆），
    // 幾乎都命中大區塊保留清單（不改映射），卻每次取完整寫鎖，排空並擋住渲染執行緒的 D3D12 錄製（圖形讀者）。
    // 只有確定不改映射時才改用狀態寫鎖：
    // - HeapAlloc：大小超過 guest heap 範圍（客體配置區直接返回 0），取整級距的保留清單有區塊，且該區塊各映射段可寫、
    //   不可執行、非寫入時複製（清零不會引發私有化、可執行寫入紀錄或錯誤）。
    // - HeapFree：非 guest heap 區塊、屬於該 heap，且保留清單在深度與額度內收得下（不淘汰、不解除映射）。
    // D3D11 的 worker Map 資格判定會在圖形鎖內讀 allocations_（圖形讀者，狀態寫者不排空它），曾建立 D3D11 裝置內容時一律照舊
    //（D3D12 程式只經 DXGI 用到橋接層，不受影響）。
    // 分支與 allocate_heap／retain_heap_quick 對應；萬一走到會改映射的分支，該處在改動前拋出例外交回完整路徑。
    // X64ARM_HEAP_STATE_WRITER=0 關閉（對照）。
    static const bool heap_state_writer=[] {const auto* value=std::getenv("X64ARM_HEAP_STATE_WRITER");return !value || std::string_view(value)!="0";}();
    const auto heap_state_only=[&](std::string_view symbol) noexcept -> bool {
        if(!heap_state_writer || !plain_state_writer || x86_ || detail::d3d11_device_contexts(d3d11_.get()) || !detail::ParallelMappingLock::split())return false;
        // CRT malloc／free 走同一組 allocate_heap／free_heap（process heap、無旗標，引數在 RCX）。
        const bool crt=symbol=="malloc" || symbol=="free";
        if(symbol!="HeapAlloc" && symbol!="HeapFree" && !crt)return false;
        try{
            using namespace detail::guest_heap_layout;
            const auto heap=crt?process_heap:state.reg(Gpr::Rcx);const auto flags=crt?UINT32_C(0):static_cast<std::uint32_t>(state.reg(Gpr::Rdx));
            if(executable_heaps_.contains(heap))return false;
            const auto private_heap=runtime_.private_heaps.find(heap);
            if(heap!=process_heap && private_heap==runtime_.private_heaps.end())return false;
            // 可成長（無容量上限）的 heap 才有大區塊清單。
            if(heap!=process_heap && private_heap->second.first)return false;
            if(symbol=="HeapAlloc" || symbol=="malloc"){
                if(flags&~UINT32_C(0xd))return false;
                const auto requested=crt?state.reg(Gpr::Rcx):state.reg(Gpr::R8);
                if(requested<=guest_heap_limit+guest_heap_aligned_header || requested>heap_large_quick_max_x64)return false;
                if(!runtime_.next_heap_generation || runtime_.next_heap_generation>=UINT64_C(0x8000000000000000))return false;
                static const bool classes=[]{const auto* value=std::getenv("X64ARM_HEAP_LARGE_CLASSES");const auto* large=std::getenv("X64ARM_HEAP_LARGE_QUICK");
                    return (!value || std::string_view(value)!="0") && (!large || std::string_view(large)!="0");}();
                const auto logical=static_cast<std::size_t>((requested+15)&~UINT64_C(15));
                const auto size=classes?heap_large_class(logical):logical;
                if(size<=heap_quick_classes*16 || size>heap_large_quick_max_x64)return false;
                const auto bins=heap_quick_bins_.find(heap);if(bins==heap_quick_bins_.end())return false;
                const auto list=bins->second.large.find(size);if(list==bins->second.large.end() || list->second.empty())return false;
                const auto address=list->second.back();
                const auto quick=heap_quick_blocks_.find(address);
                if(quick==heap_quick_blocks_.end() || quick->second.size!=size || quick->second.heap!=heap || allocations_.contains(address))return false;
                // 清零只寫入既有映射（GuestMemory::fill）：逐段核對可寫、不可執行（不產生可執行寫入紀錄）、非寫入時複製（不私有化）。
                // 工作集觀測（InitializeProcessForWsWatch）的觸頁紀錄以原子槽與自帶互斥鎖記錄，worker 讀者本來就並行呼叫，不需排除。
                // 大區塊常跨數個映射段，不能要求整段同一 backing（native_private_span）。
                for(auto cursor=address,end=address+logical;cursor<end;){
                    const auto mapping=memory.query(GuestAddress{cursor});
                    if(!mapping || !(mapping->permissions&permission(Access::Write)) || (mapping->permissions&permission(Access::Execute)) ||
                       memory.is_copy_on_write(GuestAddress{cursor}))return false;
                    cursor=mapping->base.value+mapping->size;
                }
                return true;
            }
            if(flags&~UINT32_C(5))return false;
            const auto pointer=crt?state.reg(Gpr::Rcx):state.reg(Gpr::R8);
            if(!pointer || guest_heap_contains(pointer))return false;
            const auto allocation=allocations_.find(pointer);if(allocation==allocations_.end())return false;
            const auto owner=runtime_.heap_owners.find(pointer);
            if(owner==runtime_.heap_owners.end()?heap!=process_heap:owner->second!=heap)return false;
            static const bool large_enabled=[]{const auto* value=std::getenv("X64ARM_HEAP_LARGE_QUICK");return !value || std::string_view(value)!="0";}();
            const auto size=heap_extent(pointer,allocation->second);
            if(!large_enabled || !size || (size&15U) || size<=heap_quick_classes*16 || size<heap_large_quick_min || size>heap_large_quick_max_x64)return false;
            const auto bins=heap_quick_bins_.find(heap);
            if(bins==heap_quick_bins_.end())return size<=heap_large_class_budget;
            if(const auto same=bins->second.large.find(size);same!=bins->second.large.end() && same->second.size()>=heap_large_class_depth)return false;
            return bins->second.large_bytes+size<=heap_large_class_budget;
        }catch(...){return false;}
    };
    // 直接 syscall（與尾呼叫包裝）轉入的服務完成後，下一步一定是返回入口（callbacks+0xe0）：只還原這條執行緒的 syscall 框架。
    // 原本另一次協調者往返、再取一次完整寫鎖（FH6 遊玩中每秒約 3,000 次）；接在同一次持鎖內完成。
    // 插樁框架與堆疊不符的情況留給原本的返回路徑。X64ARM_LOCAL_SYSCALL_RETURN_FOLD=0 關閉。
    static const bool fold_system_return=[] {const auto* value=std::getenv("X64ARM_LOCAL_SYSCALL_RETURN_FOLD");return !value || std::string_view(value)!="0";}();
    // state_only：呼叫端已核對這次只改 handle／等待物件表、TEB 與自己的堆疊（見 plain_state_only），可用狀態寫鎖。
    bool local_objects_signaled=false; // 本地服務完成後要解析物件等待（overlapped 讀取的完成事件、檔案 handle 發訊）。
    std::optional<std::uint64_t> posted_port; // 本地服務可能投遞了完成封包：要解析的埠，0 為任何埠。
    const auto run_plain_local=[&](std::string_view symbol,std::string_view family,auto&& invoke,bool state_only=false)->bool{
        // TEB 與 LastError 欄位依客體寬度（x86 只經由 internal-wasapi 進來，見下方 x86_local_wasapi）。
        const auto teb=x86_?state.fs_base:state.gs_base;
        const auto key=resident_context_key(state);const auto thread=threads_.items.find(key);
        if(thread==threads_.items.end() || thread->second.teb!=teb)return false;
        // WASAPI 物件表與方法只由協調者執行，與音訊回呼共用的 PCM 自有互斥鎖。這些方法只回 HRESULT，
        // 不借用 threads_.current、LastError 或 errno，不啟動回呼或發訊。與 worker 並行時只需固定映射。
        // 先在同一讀鎖內檢查所有寫入範圍，失敗先釋放再走一般完整寫鎖，不能從讀鎖直接升級。
        static const bool audio_read=[] {const auto* value=std::getenv("X64ARM_WASAPI_SHARED_MAPPING");return !value || *value!='0';}();
        if(audio_read && !x86_ && family=="internal-wasapi" && detail::ParallelMappingLock::split()){
            const std::shared_lock guard{detail::parallel_mapping_mutex()};
            if(wasapi::shared_mapping_call(wasapi_.get(),memory,symbol,state.reg(Gpr::Rcx),state.reg(Gpr::Rdx),state.reg(Gpr::R8))){
                entry_runtime_profile::Scope duration(entry_runtime_profile::Kind::Service,state.rip.value,symbol);
                const auto saved=state;
                try{
                    const LocalCodeSources sources{memory};
                    if(invoke()){state=saved;return false;}
                }catch(...){state=saved;return false;}
                ++state.tsc;state.rep_compare={};
                return true;
            }
        }
        // loader lock 的釋放會通知等待載入的執行緒，留在完整路徑。
        if(!x86_ && symbol.find("CriticalSection")!=std::string_view::npos && state.reg(Gpr::Rcx)==peb_base_.value+0x800)return false;
        // 取出訊息後才執行 GETMESSAGE／CBT hook；必須在改動佇列前選擇可啟動回呼的完整路徑。provider 在找到要取出的訊息、改動佇列前
        // 自行拒絕（windows_gui.cpp），佇列沒有符合的訊息時（遊戲迴圈每幀的空 PeekMessage）不呼叫 hook，裝有 hook 的程式也照常本地完成。
        // X64ARM_LOCAL_PEEK_HOOK_LATE=0 恢復「有這類 hook 就一律交回」。
        static const bool peek_hook_late=[] {const auto* value=std::getenv("X64ARM_LOCAL_PEEK_HOOK_LATE");return !value || std::string_view(value)!="0";}();
        if(!peek_hook_late && (symbol.starts_with("PeekMessage") || symbol.starts_with("GetMessage")) &&
           std::any_of(gui_.hooks.begin(),gui_.hooks.end(),[](const auto& item){return item.second.type==3 || item.second.type==5;}))return false;
        // 會抽取宿主事件的 GUI 服務先在不持獨占映射鎖時向 Cocoa 抽取（nextEventMatchingMask 每次約 40 µs；原本在持鎖的 pump_gui 內
        // 執行，期間 worker 上的 D3D11 服務全在讀鎖讓出——雙人成行協調者每秒約 600 次 PeekMessage，占持鎖時間約四分之一）。
        // 持鎖後 pump_gui 的 poll_for(0) 直接取用已抽到的事件；協調者即宿主主執行緒，AppKit 只在此執行緒使用。X64ARM_GUI_PREFETCH=0 關閉。
        static const bool prefetch_gui=[] {const auto* value=std::getenv("X64ARM_GUI_PREFETCH");return !value || std::string_view(value)!="0";}();
        if(prefetch_gui && native_gui_ && (symbol.starts_with("PeekMessage") || symbol.starts_with("GetMessage") || symbol.starts_with("MsgWaitForMultipleObjects") ||
           symbol=="WaitMessage" || symbol=="GetQueueStatus" || symbol=="GetAsyncKeyState" || symbol=="GetLastInputInfo" ||
           symbol=="mouse_event" || symbol=="keybd_event" || symbol=="SendInput"))native_gui_->prefetch_events();
        // 本地 SetupDiGetClassDevs 的裝置盤點要列舉 IOKit USB 拓撲（每次數毫秒）：先在鎖外列舉，持獨占鎖時只同步表格。
        if(family=="setupapi.dll" && symbol.starts_with("SetupDiGetClassDevs"))usb_prefetch_=usb_backend().devices();
        // 診斷：X64ARM_TRACE_LOCAL_LOCK_WAIT=<毫秒> 時，本地服務取獨占映射鎖的等待與持鎖執行時間任一超過門檻就列出。
        static const std::uint64_t lock_wait_threshold=[] {const auto* value=std::getenv("X64ARM_TRACE_LOCAL_LOCK_WAIT");
            return value?static_cast<std::uint64_t>(std::strtoull(value,nullptr,10))*1000U:UINT64_C(0);}();
        const auto lock_requested=lock_wait_threshold?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
        const bool heap_state=(family=="kernel32.dll" || (family=="crt" && !x86_)) && heap_state_only(symbol);
        // 取鎖統計依標籤彙整：狀態寫鎖的 heap 呼叫另列，才看得出預檢命中率。
        const detail::ParallelMappingLock::SiteLabel site_label{!heap_state?symbol.data():symbol=="HeapAlloc"?"HeapAlloc（狀態寫鎖）":symbol=="HeapFree"?"HeapFree（狀態寫鎖）":
            symbol=="malloc"?"malloc（狀態寫鎖）":"free（狀態寫鎖）"};
        const detail::ParallelMappingLock::StateWriter mapping_guard{detail::parallel_mapping_mutex(),!(state_only || heap_state || plain_state_only(symbol,family))};
        const detail::HeapStateWriterScope heap_state_scope{heap_state};
        struct LockReport {
            std::uint64_t threshold;std::string_view symbol;std::chrono::steady_clock::time_point requested,acquired;
            ~LockReport(){if(!threshold)return;const auto now=std::chrono::steady_clock::now();
                const auto wait=std::chrono::duration_cast<std::chrono::microseconds>(acquired-requested).count(),held=std::chrono::duration_cast<std::chrono::microseconds>(now-acquired).count();
                if(static_cast<std::uint64_t>(wait)>=threshold || static_cast<std::uint64_t>(held)>=threshold)
                    std::fprintf(stderr,"local_lock symbol=%.*s wait_us=%lld held_us=%lld\n",static_cast<int>(symbol.size()),symbol.data(),static_cast<long long>(wait),static_cast<long long>(held));}
        } lock_report{lock_wait_threshold,symbol,lock_requested,lock_wait_threshold?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{}};
        const GuestAddress error_slot{teb+(x86_?X64ARM_TLS_X86_ERROR_OFFSET:X64ARM_TLS_X64_ERROR_OFFSET)};
        const auto entry_error=static_cast<std::uint32_t>(memory.load(error_slot,32));
        const auto previous=threads_.current;const auto saved_error=last_error_;const auto saved_errno=runtime_.errno_cell;
        const auto entry_state=state;bool completed=false;
        // 與 D3D11 本地路徑相同：完成時呼叫者若是目前執行緒，保留服務更新後的 last_error_；拒絕時全部還原。
        struct Restore {
            WindowsServices& self;std::uint64_t previous,current;std::uint32_t error;std::uint64_t errno_cell;const bool& completed;
            ~Restore(){self.local_plain_service_=self.local_callback_frames_=self.local_callback_start_=self.direct_file_io_=false;self.usb_prefetch_.reset();self.threads_.current=previous;self.runtime_.errno_cell=errno_cell;
                if(!completed || current!=previous)self.last_error_=error;}
        } restore{*this,previous,key,saved_error,saved_errno,completed};
        // 取出訊息後的 GETMESSAGE hook 與 DispatchMessage 的視窗程序直接在本地啟動：換入呼叫執行緒的回呼框架、排序與例外狀態（schedule 換出時
        // 才存回執行緒表），回呼返回由上面的一般回呼返回承接。Steam 覆蓋層替遊戲視窗裝 GETMESSAGE hook，取得每個訊息原本都全停。
        // X64ARM_LOCAL_CALLBACK_START=0 關閉。
        static const bool callback_start=[] {const auto* value=std::getenv("X64ARM_LOCAL_CALLBACK_START");return !value || std::string_view(value)!="0";}();
        const bool callback_frames=callback_start && ((family=="kernel32.dll" && (symbol=="ReadFile" || symbol=="WriteFile")) || family=="user32.dll") &&
            (family=="kernel32.dll" || symbol.starts_with("PeekMessage") || symbol.starts_with("GetMessage") || symbol.starts_with("DispatchMessage") || symbol=="CallNextHookEx");
        struct Frames {
            WindowsServices& self;GuestThread* thread;
            void swap() noexcept {std::swap(self.runtime_.callbacks,thread->callbacks);std::swap(self.runtime_.sorts,thread->sorts);std::swap(self.exceptions_.stack,thread->exceptions);}
            ~Frames(){if(thread)swap();}
        } frames{*this,callback_frames && key!=previous?&thread->second:nullptr};
        if(frames.thread)frames.swap();
        threads_.current=key;last_error_=entry_error;
        if(thread->second.errno_cell)runtime_.errno_cell=thread->second.errno_cell;
        local_plain_service_=true;local_callback_frames_=callback_frames;
        entry_runtime_profile::Scope duration(entry_runtime_profile::Kind::Service,state.rip.value,symbol);
        std::optional<std::uint32_t> result;
        try{const LocalCodeSources sources{memory};result=invoke();}
        catch(const service_callback::Suspended&){} // 已在本地啟動客體回呼，由回呼返回接續原 API（見 native_file_return）。
        catch(const LocalServiceRefused& refused){trace_local_refusal(symbol,refused.where.file_name(),refused.where.line(),refused.detail);state=entry_state;return false;}
        catch(const std::exception& error){trace_local_refusal(symbol,error.what(),0,0);state=entry_state;return false;}
        catch(...){trace_local_refusal(symbol,"unknown",0,0);state=entry_state;return false;}
        if(result){state=entry_state;return false;} // 終止程序的錯誤路徑由完整入口重做並回報。
        local_plain_service_=local_callback_frames_=local_callback_start_=false;
        if(last_error_!=entry_error)memory.store(error_slot,32,last_error_);
        completed=true;
        if(fold_system_return && !x86_ && state.rip.value==callback_return_.value+0xe0)
            if(const auto self=threads_.items.find(key);self!=threads_.items.end() && !self->second.system_calls.empty() &&
               !self->second.system_calls.back().instrumented && self->second.system_calls.back().expected_stack==state.reg(Gpr::Rsp)){
                const auto serviced=state;const auto serviced_error=last_error_;bool returned=false;
                // 框架在所有可能失敗的步驟之後才彈出：失敗時還原到服務剛完成的狀態，由原本的返回路徑處理。
                try{++state.tsc;returned=!finish_system_call(state,memory);}catch(...){returned=false;}
                if(!returned){state=serviced;last_error_=serviced_error;}
                else{
                    resident_service_requests_.erase(key);
                    if(last_error_!=serviced_error)memory.store(error_slot,32,last_error_);
                }
            }
        // 本地 WASAPI 只有提交 PCM 或結束空間音訊更新會觸發串流事件。查詢與逐個物件取緩衝
        // 不會發訊，不要每次都掃描所有等待者，也不要清除尚未到期的延後物件檢查。
        if((family=="internal-wasapi" && (symbol=="R_ReleaseBuffer" || symbol=="SS_EndUpdatingAudioObjects")) || local_objects_signaled){
            threads_.current=previous;runtime_.errno_cell=saved_errno;
            (void)resolve_thread_waits(memory,ThreadWakeScope::Objects);
        }
        if(posted_port){
            threads_.current=previous;runtime_.errno_cell=saved_errno;
            // 交出工作的呼叫者短暫保住 vCPU（與 SetEvent 相同，見 resident_preempt_plan）。
            if(resolve_thread_waits(memory,ThreadWakeScope::Completion,*posted_port))
                if(const auto caller=threads_.items.find(key);caller!=threads_.items.end())caller->second.wake_grant_ticks=detail::monotonic_ticks();
        }
        ++state.tsc;state.rep_compare={};
        return true;
    };
    // 一般檔案的同步讀取與位置／大小查詢：只讀寫檔案位置（自帶鎖）、宿主檔案與參數指向的客體記憶體，不阻塞、不啟動回呼、不改映射。
    // 只收本程序的宿主檔案 handle：管線、序列埠、HID、USB、目錄、標準串流與綁定 I/O 完成埠者交回完整路徑；ReadFile 另須非 overlapped。
    // 搬移錯誤由 provider 自己回報 998，例外一律還原後由完整路徑重做。《古墓奇兵：暗影》啟動到 Benchmark 中段 ReadFile 約 1.5 萬次、
    // 全停合計 5.5 秒（每次平均 370 µs，期間其他 vCPU 一起停住），是載入慢的主因之一。X64ARM_LOCAL_FILE_IO=0 關閉。
    static const bool local_file_io=[] {const auto* value=std::getenv("X64ARM_LOCAL_FILE_IO");return !value || std::string_view(value)!="0";}();
    const auto regular_file=[&](std::uint64_t handle){return local_regular_file(handle);};
    // 同步管道讀寫：已有資料可讀、或佇列放得下時不會阻塞，與重疊管道同一套完成流程。沒有資料、佇列已滿或對端已關閉者由完整路徑登記等待
    // 或回報錯誤。X64ARM_LOCAL_SYNC_PIPE=0 關閉。
    static const bool local_sync_pipe=[] {const auto* value=std::getenv("X64ARM_LOCAL_SYNC_PIPE");return !value || std::string_view(value)!="0";}();
    const auto sync_pipe_ready=[&](std::uint64_t handle,bool writing,std::uint64_t bytes){
        if(!local_sync_pipe)return false;
        const auto file=files_.find(handle);
        return file!=files_.end() && file->second.pipe && !file->second.serial && !file->second.hid && !(file->second.pipe_mode&1U) && file->second.io_signaled &&
            file->second.pipe->io_ready(writing,static_cast<std::uint32_t>(bytes));
    };
    // 固定 kernel32 服務表的 Heap*（由 invoke_service 依入口分派）：與延伸描述表的一般本地服務共用流程。
    if(!x86_ && state.rip.value>=stub_base_.value && state.rip.value<stub_base_.value+services.size()*16 && !((state.rip.value-stub_base_.value)&15U)){
        const auto symbol=services[(state.rip.value-stub_base_.value)/16].name;
        if(local_heap_service(symbol))return run_plain_local(symbol,"kernel32.dll",[&]{return invoke_service(state,memory);});
        // ntdll 的 NtReadFile／NtWriteFile 被改寫：這裡只啟動對掛勾的呼叫，實際讀寫由掛勾內的系統呼叫決定，與 handle 種類無關。
        if(local_file_io && local_native_file_io && (symbol=="ReadFile" || symbol=="WriteFile")){
            bool forwarded=false;
            try{forwarded=native_file_io_forwarded(memory,state.reg(Gpr::Rcx),symbol=="WriteFile");}catch(...){forwarded=false;}
            if(forwarded)return run_plain_local(symbol,"kernel32.dll",[&]{direct_file_io_=true;return invoke_service(state,memory);});
        }
        if(local_file_io && (symbol=="ReadFile" || symbol=="SetFilePointerEx" || symbol=="GetFileSizeEx" || (symbol=="WriteFile" && detail::local_query_enabled(32))) &&
           regular_file(state.reg(Gpr::Rcx))){
            bool eligible=true;
            if(symbol=="ReadFile" || symbol=="WriteFile"){
                // 同步讀取：第四參數 lpNumberOfBytesRead 必須存在。overlapped 讀取（第五參數 lpOverlapped，[rsp+0x28]）：一般檔案在
                // provider 內同步完成（寫 OVERLAPPED 狀態、設完成事件與檔案 handle 的訊號），沒綁 I/O 完成埠（local_regular_file 已排除）
                // 就不送完成封包、不排 APC；完成後在同一把鎖內解析物件等待，喚醒等完成事件／handle 的執行緒。worker 已在鎖外預讀
                //（file_read_prefetch），這裡多半只剩搬入與完成流程。FH6 開放世界每秒約 150 次 overlapped ReadFile 原本每次全停。
                // X64ARM_LOCAL_OVERLAPPED_READ=0 恢復交回完整路徑。
                static const bool local_overlapped_read=[] {const auto* value=std::getenv("X64ARM_LOCAL_OVERLAPPED_READ");return !value || std::string_view(value)!="0";}();
                try{
                    const auto overlapped=memory.load(GuestAddress{state.reg(Gpr::Rsp)+0x28},64);
                    eligible=overlapped?local_overlapped_read:state.reg(Gpr::R9)!=0;
                    local_objects_signaled=eligible && overlapped!=0;
                }catch(...){eligible=false;}
            }
            if(eligible)return run_plain_local(symbol,"kernel32.dll",[&]{
                std::optional<process_io::Scope> io_scope;if(symbol=="WriteFile")io_scope.emplace(runtime_.io_counters,io_publisher_.get());
                return invoke_service(state,memory);
            });
        }
        // 具名／匿名管道的重疊讀寫：以重疊旗標開啟的端點與第五參數 lpOverlapped 都在時不會阻塞——讀寫嘗試一次，未完成就排入待命清單回
        // ERROR_IO_PENDING。完成者會設事件、投遞封包，完成後在同一把鎖內解析兩種等待。Chromium 的行程間訊息全走這條路（Steam 商店頁捲動
        // 約 13 秒有 5,400 次寫入、4,400 次讀取原本每次全停）。mailslot、同步端點與要排 APC 的 *Ex 交回完整路徑。
        // X64ARM_LOCAL_PIPE_IO=0 關閉。
        static const bool local_pipe_io=[] {const auto* value=std::getenv("X64ARM_LOCAL_PIPE_IO");return !value || std::string_view(value)!="0";}();
        if(local_pipe_io && (symbol=="ReadFile" || symbol=="WriteFile")){
            const auto file=files_.find(state.reg(Gpr::Rcx));std::uint64_t overlapped=0;
            if(file!=files_.end() && file->second.pipe && !file->second.serial && !file->second.hid && !(file->second.mode&0x30U) &&
               !(file->second.pipe_mode&1U) && !file->second.pipe->mailslot())
                try{overlapped=memory.load(GuestAddress{state.reg(Gpr::Rsp)+0x28},64);}catch(...){overlapped=0;}
            // 沒有 OVERLAPPED 的讀寫（呼叫者等到完成）：立即可完成者走同一流程。小於 4 KiB 的多半已在 worker 完成，這裡是較大的與訊息模式。
            bool immediate=false;
            if(!overlapped && state.reg(Gpr::R9))
                try{immediate=!memory.load(GuestAddress{state.reg(Gpr::Rsp)+0x28},64) && sync_pipe_ready(state.reg(Gpr::Rcx),symbol=="WriteFile",state.reg(Gpr::R8));}catch(...){immediate=false;}
            if(overlapped || immediate){
                local_objects_signaled=true;posted_port=0;
                return run_plain_local(symbol,"kernel32.dll",[&]{
                    process_io::Scope io_scope(runtime_.io_counters,io_publisher_.get()); // 與完整入口相同計入程序 I/O 統計。
                    return invoke_service(state,memory);
                });
            }
        }
        // 一般磁碟檔案的開啟與關閉：只改檔案表、宿主檔案與共用檔案紀錄，不阻塞、不排程、不改映射。CreateFile 家族的資格由 invoke_file_open
        // 在本地模式下自行核對（裝置、管道、保留名稱、範本檔與改寫的 NtCreateFile 在副作用前拒絕）；CloseHandle 只收一般檔案、沒有待處理
        // I/O（取消會完成要求並喚醒等待者）且沒有執行緒正在等待該 handle 者，NtClose 被改寫時 provider 啟動回呼前即被拒絕。
        // FH6 啟動到 MuThread 約 6,500 次 CreateFileW、1.7 萬次 CloseHandle 原本幾乎都全停（合計約 5.8 秒、期間其他 vCPU 一起停住）。
        // X64ARM_LOCAL_FILE_OPEN=0 關閉。
        static const bool local_file_open=[] {const auto* value=std::getenv("X64ARM_LOCAL_FILE_OPEN");return !value || std::string_view(value)!="0";}();
        // 本地開檔只改檔案表、handle 旗標與位置表、TEB 的 LastError 與宿主檔案／共用檔案紀錄，只讀客體的路徑與安全屬性，
        // 不插入／刪除區域、不寫寫入時複製頁：取狀態寫鎖，圖形範圍讀者（D3D12 錄製、D3D11 繪製、memcpy 類）不必等它。
        // 每次開檔在鎖內約 0.3～1.3 ms（共用檔案紀錄、逐層解析）；FH6 載入 0～80 秒期間完整寫鎖讓渲染執行緒的錄製共停約 3.3 秒。
        // X64ARM_LOCAL_FILE_OPEN_STATE_WRITER=0 恢復完整寫鎖（對照）。
        static const bool file_open_state_writer=[] {const auto* value=std::getenv("X64ARM_LOCAL_FILE_OPEN_STATE_WRITER");return !value || std::string_view(value)!="0";}();
        // 鎖外預先開檔：唯讀存取、OPEN_EXISTING、沒有範本與 DELETE_ON_CLOSE 的一般磁碟路徑，先在不持映射鎖時完成宿主端開檔
        //（逐層解析、open、跨程序共用檔案紀錄與租約），鎖內只做共用衝突檢查與檔案表登錄。FH6 載入約 7,800 次開檔，每次原本在鎖內
        // 約 450 µs，期間 worker 的一般服務（HeapAlloc、ReleaseSemaphore、ReadFile…）共等約 4.4 秒。協調者是唯一執行開檔與改動檔案表、
        // 區域表、權杖表的執行緒（worker 的同步讀檔只查檔案表與個別 HostFile），鎖外只讀客體路徑與權杖表、只動檔案系統物件。
        // 安全內容只在結果必定與鎖內相同時預先設定：呼叫執行緒沒有模擬權杖（有效權杖為主權杖 1）；主權杖已跨程序共用（效能計數器、
        // 其他程序開啟本程序權杖等）時記下共用權杖版本，鎖內刷新後版本相同才取用（FH6 開機約 15 秒後主權杖即被共用）。
        // 這類開檔不建立、不截斷檔案；鎖內若判定共用衝突或其他錯誤，未取用的開檔在本地服務結束時解構並釋放租約。
        // X64ARM_FILE_OPEN_PREFETCH=0 關閉。
        static const bool file_open_prefetch_enabled=[] {const auto* value=std::getenv("X64ARM_FILE_OPEN_PREFETCH");return !value || std::string_view(value)!="0";}();
        if(local_file_open && (symbol=="CreateFileW" || symbol=="CreateFileA" || symbol=="CreateFile2")){
            struct PrefetchClear {~PrefetchClear(){detail::file_open_prefetch()={};}} prefetch_clear;
            if(file_open_prefetch_enabled && symbol!="CreateFile2"){
                auto& slot=detail::file_open_prefetch();slot={};
                try{
                    const auto rsp=state.reg(Gpr::Rsp),pointer=state.reg(Gpr::Rcx);
                    const auto disposition=static_cast<std::uint32_t>(memory.load(GuestAddress{rsp+0x28},64));
                    const auto flags=static_cast<std::uint32_t>(memory.load(GuestAddress{rsp+0x30},64));
                    const auto template_handle=memory.load(GuestAddress{rsp+0x38},64);
                    const auto sharing=static_cast<std::uint32_t>(state.reg(Gpr::R8));
                    const auto access=security::mapped_access(static_cast<std::uint32_t>(state.reg(Gpr::Rdx)),{0x120089U,0x120116U,0x1200a0U,0x1f01ffU});
                    const auto key=resident_context_key(state);const auto thread=threads_.items.find(key);
                    const auto primary=runtime_.token_objects.find(1);
                    const bool eligible=pointer && disposition==3 && !template_handle && !(sharing&~7U) && !(flags&~0xfe3f01a7U) && !(flags&0x04000000U) &&
                        !(access&~0x001200a9U) && filesystem_.writable() && runtime_.network.external_io &&
                        thread!=threads_.items.end() && thread->second.teb==state.gs_base && !thread->second.impersonation_token &&
                        primary!=runtime_.token_objects.end() && !mutating_shared_token_ &&
                        !native_file_entry(memory,"NtCreateFile").second;
                    if(eligible){
                        const auto guest_path=symbol=="CreateFileA"?ansi_to_utf16(read_ansi(memory,pointer)):read_utf16(memory,GuestAddress{pointer});
                        // 與 invoke_file_open 的本地模式資格相同：磁碟機絕對路徑或不以 \ 開頭的相對路徑，最後一段不是 DOS 保留裝置名稱。
                        const std::u16string_view path(guest_path);
                        const bool drive=path.size()>=3 && ((path[0]|0x20)>=u'a' && (path[0]|0x20)<=u'z') && path[1]==u':' && (path[2]==u'\\' || path[2]==u'/');
                        const bool relative=!path.empty() && path[0]!=u'\\' && path[0]!=u'/' && path.find(u':')==std::u16string_view::npos;
                        auto leaf=path.substr(path.find_last_of(u"\\/")==std::u16string_view::npos?0:path.find_last_of(u"\\/")+1);
                        if(const auto dot=leaf.find(u'.');dot!=std::u16string_view::npos)leaf=leaf.substr(0,dot);
                        while(!leaf.empty() && leaf.back()==u' ')leaf.remove_suffix(1);
                        std::string device;for(const auto c:leaf)device.push_back(c<128?static_cast<char>(c|((c>=u'A' && c<=u'Z')?0x20:0)):'?');
                        const bool reserved=device=="con" || device=="prn" || device=="aux" || device=="nul" || device=="conin$" || device=="conout$" ||
                            (device.size()==4 && (device.starts_with("com") || device.starts_with("lpt")) && device[3]>='0' && device[3]<='9');
                        if((drive || relative) && !reserved && detail::globalroot_file_path(path).empty()){
                            static const bool profile=[] {const auto* value=std::getenv("X64ARM_FILE_OPEN_PROFILE");return value && std::string_view(value)=="1";}();
                            const auto cpu_now=[]() noexcept -> std::uint64_t {timespec stamp{};
                                return clock_gettime(CLOCK_THREAD_CPUTIME_ID,&stamp)?0:static_cast<std::uint64_t>(stamp.tv_sec)*1000000000ULL+static_cast<std::uint64_t>(stamp.tv_nsec);};
                            const auto started=profile?cpu_now():0;
                            const auto& token=primary->second;filesystem_.set_security_context(token,token.user.sid,token.primary_group);
                            auto host_path=utf16_to_utf8(guest_path);const auto security_pointer=state.reg(Gpr::R9);
                            auto opened=filesystem_.open_host(host_path,access,3,flags,sharing,[&]{return file_creation_descriptor(memory,security_pointer,false);});
                            slot.path=std::move(host_path);slot.access=access;slot.sharing=sharing;slot.flags=flags;slot.thread=key;slot.opened=std::move(opened);
                            slot.token_shared=shared_tokens_.contains(1);
                            if(const auto revision=shared_token_revisions_.find(1);revision!=shared_token_revisions_.end())slot.token_revision=revision->second;
                            slot.cpu_ns=profile?cpu_now()-started:0;slot.valid=true;
                        }
                    }
                }catch(...){slot={};}
            }
            return run_plain_local(symbol,"kernel32.dll",[&]{return invoke_service(state,memory);},plain_state_writer && file_open_state_writer);
        }
        if(symbol=="CloseHandle"){
            // 一般磁碟檔案（見上）與下列未具名事件／號誌的關閉資格共用 local_close_eligible（NtClose 的本地內嵌關閉也用同一份）。
            // 未具名的本程序事件／號誌的 CloseHandle：與本地建立（下方 local_sync_create）對稱，只從等待物件表移除，不阻塞、不喚醒、不啟動回呼、
            // 不改映射；worker 上讀寫等待物件表的服務都持共用映射鎖，與本地流程的獨占鎖互斥。有執行緒正在等待該 handle（關閉時要改掛保留參照）、
            // 執行緒池已登記等待、等待完成封包、待處理 I/O 以它為完成事件、具名或跨程序物件，一律留在完整路徑。
            // FH6 標題每幀建立並關閉 2～3 個號誌，原本每次關閉都全體靜止（每秒約 260 次、各 vCPU 合計約 180 ms）。X64ARM_LOCAL_SYNC_CLOSE=0 關閉。
            // NtClose 被改寫（保護層掛勾）時，x64 的 CloseHandle 只把呼叫改成尾跳到掛勾（tail_call_native_bool），不碰任何 handle 表，
            // 任何種類都可本地完成；真正的關閉由掛勾內的 NtClose 依自己的資格決定。MONSTER HUNTER RISE 4 vCPU 每秒約 2,850 次。
            const auto handle=state.reg(Gpr::Rcx);
            bool hooked=false;
            if(!x86_)try{hooked=native_file_entry(memory,"NtClose").second;}catch(const HostCallFault&){hooked=false;}catch(const MemoryFault&){hooked=false;}
            if(hooked && detail::worker_close_tail_enabled())detail::worker_close_stub().store(state.rip.value,std::memory_order_relaxed); // 之後由 worker 本地尾跳（見 worker_exception）。
            if(hooked || local_close_eligible(handle))return run_plain_local(symbol,"kernel32.dll",[&]{return invoke_service(state,memory);},(hooked && plain_state_writer) || close_state_only(handle));
        }
    }
    const auto begin=stub_base_.value+services.size()*16;
    const auto table=runtime_service_descriptors();
    if(state.rip.value<begin || (state.rip.value-begin)%16 || (state.rip.value-begin)/16>=table.size())return false;
    const auto& descriptor=table[(state.rip.value-begin)/16];
    // 登錄只查驗客體堆疊及目標權限，寫入宿主端回呼表，無須等候圖形讀者。
    // 沿用一般服務的呼叫執行緒、故障回退及系統呼叫返回處理。
    if(!x86_ && descriptor.family=="crt" && detail::exit_registration(descriptor.symbol) && plain_local_service(descriptor))
        return run_plain_local(descriptor.symbol,descriptor.family,[&]{return invoke_runtime(state,memory,descriptor);},plain_state_writer);
    // D3D11 裝置內容方法：在其他 worker 繼續執行時由協調者完成，不必全體靜止（DQ3 強制平行時占協調服務大宗）。
    // 只操作圖形物件表與 Metal 命令執行緒；資格見 d3d11_local_eligible，物件銷毀延到下一次非本地 D3D11 呼叫。
    // 不切換 context、不排程、不執行客體回呼。X64ARM_LOCAL_GRAPHICS_SERVICE=0 關閉。
    static const bool local_graphics=[] {const auto* value=std::getenv("X64ARM_LOCAL_GRAPHICS_SERVICE");return !value || std::string_view(value)!="0";}();
    if(local_graphics && (!x86_ || x86_graphics_parallel_enabled()) && graphics_local_service((state.rip.value-begin)/16) &&
       !dxgi_guest_layers() && !(detail::d3d11_stream_full_request().load(std::memory_order_relaxed) && detail::d3d11_stream_full_request().exchange(false,std::memory_order_acq_rel))){
        // 先等 D3D11 命令串流清空（取映射鎖之前，見 d3d11_command_stream.inc）。裝置建立不依賴佇列，不必等。
        d3d11_stream_coordinated(state,memory,device_creation_service(detail::stub_service_symbol(stub_base_,state.rip)));
        // 鎖順序與 worker 服務相同：映射 → D3D11。反過來會與持映射共用鎖、等待 D3D11 鎖的 worker 互鎖
        // （DQ3 強制平行讀檔時整個程序停住）。COW 等映射變動期間不得有 worker 服務查表（見 parallel_mapping_mutex）。
        const std::unique_lock mapping_guard(detail::parallel_mapping_mutex());
        std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
        // 協調者本地完成非持久 Map／Unmap、延遲內容 Map 與寫入持久映射資源的複製（配置／釋放 heap），不必全停。
        // 2026-10-24 DQ3 開啟時的 UE4 崩潰與 worker 純量／REP 路徑未持映射鎖同類（2026-10-31 修正）；修正後 DQ3 與雙人成行
        // 交錯量測皆無崩潰，改為預設開啟。X64ARM_LOCAL_GRAPHICS_MAP=0 關閉。
        static const bool coordinator_maps=[] {const auto* value=std::getenv("X64ARM_LOCAL_GRAPHICS_MAP");return !value || std::string_view(value)!="0";}();
        if(!d3d11_local_eligible(state,memory,descriptor,coordinator_maps)){detail::d3d11_note_local_refusal(descriptor.symbol);return false;}
        const auto key=resident_context_key(state);const auto thread=threads_.items.find(key);
        const auto teb=x86_?state.fs_base:state.gs_base;
        if(thread==threads_.items.end() || thread->second.teb!=teb)return false;
        const auto previous=threads_.current;const auto saved_error=last_error_;
        const GuestAddress error_slot{teb+(x86_?X64ARM_TLS_X86_ERROR_OFFSET:X64ARM_TLS_X64_ERROR_OFFSET)};
        const auto entry_error=static_cast<std::uint32_t>(memory.load(error_slot,32));
        // 協調者持獨占映射鎖，worker 服務不會同時讀寫 heap 或區域表：建立方法可配置 heap、Release 可立即銷毀並清空
        // worker 延後的銷毀清單（graphics_local 只標記 worker 上的 D3D11 服務）。
        struct Restore {
            WindowsServices& self;std::uint64_t previous,current;std::uint32_t error;
            ~Restore(){self.threads_.current=previous;if(current!=previous)self.last_error_=error;}
        } restore{*this,previous,key,saved_error};
        threads_.current=key;last_error_=entry_error;
        entry_runtime_profile::Scope duration(entry_runtime_profile::Kind::Service,state.rip.value,descriptor.symbol);
        struct CoordinatorLocal {~CoordinatorLocal(){graphics_coordinator_local()=false;}} coordinator_local;graphics_coordinator_local()=true;
        const auto result=invoke_runtime(state,memory,descriptor);
        if(result)throw std::logic_error("D3D11 本地協調服務意外終止客體");
        if(last_error_!=entry_error)memory.store(error_slot,32,last_error_);
        ++state.tsc;state.rep_compare={};
        return true;
    }
    // COM 工作記憶體（CoTaskMemAlloc／CoTaskMemRealloc／CoTaskMemFree）：配置／釋放本引擎的 process heap，並更新只由協調者修改的
    // gui_.task_allocations／shell_pidls，不啟動回呼、不阻塞，在協調者持獨占映射鎖本地完成。有執行緒持 HeapLock 時（await_heap_service
    // 可能要排程等待）留在完整路徑。仁王遊玩中每幀約 9 次（客體 XAPO 的註冊屬性），原本每次全停約 80 µs。X64ARM_LOCAL_TASK_MEMORY=0 關閉。
    static const bool local_task_memory=[] {const auto* value=std::getenv("X64ARM_LOCAL_TASK_MEMORY");return !value || std::string_view(value)!="0";}();
    if(local_task_memory && descriptor.family=="ole32.dll" && runtime_.heap_locks.empty() &&
       (descriptor.symbol=="CoTaskMemAlloc" || descriptor.symbol=="CoTaskMemRealloc" || descriptor.symbol=="CoTaskMemFree"))
        return run_plain_local(descriptor.symbol,descriptor.family,[&]{return invoke_runtime(state,memory,descriptor);});
    // D3D12：worker 未能直接完成的本地方法由協調者承接。建立／銷毀物件須與提交執行緒的重播串行。
    // 鎖順序與 D3D11 本地路徑相同（映射 → 圖形）。電馭判客強制平行 60 秒約 45 萬次原本每次全停。X64ARM_LOCAL_D3D12=0 關閉。
    static const bool local_d3d12=[] {const auto* value=std::getenv("X64ARM_LOCAL_D3D12");return !value || std::string_view(value)!="0";}();
    if(local_d3d12 && !x86_ && descriptor.family=="internal-d3d12" && d3d12_local_service(descriptor.symbol)){
        // 有 D3D12 提交執行緒時，本地方法除了用到 Metal 後端者（CheckFeatureSupport）都不取圖形鎖（CreateSampler 只用自帶鎖的取樣器快取）：
        // 此處持獨占映射鎖已排除所有 worker 服務；唯一並行的提交執行緒只讀表格（延遲建立的 gpu／gpu_writes 在資源分段鎖內），
        // 不碰私有資料、fence、參照計數、交換鏈索引與等待物件。持鎖重播一次數毫秒，協調者在此等待會讓其他 worker 一起停
        //（電馭判客 Benchmark 的 Queue.GetPrivateData 與 Fence.Signal 每次 0.5～0.9 ms）。
        // 資源與 PSO 建立、Release 改動表格結構（PSO 另用 Metal 後端），仍與提交執行緒的重播串行（取圖形鎖）。
        const auto& symbol=descriptor.symbol;
        // 分塊對映會改資源的磚表並可能配置後端 heap，與資源建立同樣和重播串行。
        const bool table_change=symbol.starts_with("Device.CreatePlacedResource") || symbol.starts_with("Device.CreateCommittedResource") ||
            symbol.starts_with("Device.CreateReservedResource") || symbol=="Queue.UpdateTileMappings" || symbol=="Queue.CopyTileMappings" || symbol.ends_with(".Release") ||
            symbol.starts_with("Device.CreateCommandList") || symbol=="Device.CreateCommandAllocator" || symbol=="Device.CreateRootSignature" ||
            symbol.ends_with("PipelineState") || symbol.starts_with("PipelineLibrary.Load");
        // 診斷（X64ARM_TRACE_LOCAL_D3D12_LOCKED=1，預設關閉）：本地方法一律取圖形鎖，用來判斷是否與提交執行緒重播競爭。
        static const bool force_locked=std::getenv("X64ARM_TRACE_LOCAL_D3D12_LOCKED")!=nullptr;
        const bool unlocked=!force_locked && d3d12_submitter_ && !table_change && symbol!="Device.CheckFeatureSupport" &&
            symbol!="Resource.WriteToSubresource" && symbol!="Resource.ReadFromSubresource"; // 子資源存取用到 Metal 後端，與重播串行。
        // 鎖順序仍是映射 → 圖形，但不在持獨占映射鎖時等圖形鎖：提交執行緒重播可能持有數毫秒，等待期間全部 worker 的服務都停在讀鎖。
        // 取不到就放開映射鎖、等圖形鎖空出來再重取兩者；連續三次仍被搶先才照舊持映射鎖等待（避免飢餓）。
        // X64ARM_LOCAL_D3D12_LOCK_YIELD=0 恢復一律持映射鎖等待（對照用）。
        static const bool yield_mapping=[] {const auto* value=std::getenv("X64ARM_LOCAL_D3D12_LOCK_YIELD");return !value || std::string_view(value)!="0";}();
        std::unique_lock mapping_guard(detail::parallel_mapping_mutex(),std::defer_lock);
        std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);
        const detail::ParallelMappingLock::SiteLabel site_label{symbol.data()};
        // 有提交執行緒時 Queue.Signal 只把工作排入佇列並解析等待，不改橋接層表格、映射與資源狀態：取狀態寫鎖，
        // worker 上的錄製方法（圖形範圍讀者）不必停等。X64ARM_LOCAL_PLAIN_STATE_WRITER=0 一併恢復完整寫鎖。
        std::optional<detail::ParallelMappingLock::StateWriter> state_guard;
        if(plain_state_writer && unlocked && symbol=="Queue.Signal")state_guard.emplace(detail::parallel_mapping_mutex());
        else for(unsigned attempt=0;;++attempt){
            mapping_guard.lock();
            if(unlocked || graphics_lock.try_lock())break;
            const bool held=!yield_mapping || attempt>=3;
            const auto waiting=service_counts_enabled_?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};
            if(!held)mapping_guard.unlock();
            lock_graphics(graphics_lock);
            if(service_counts_enabled_)local_graphics_wait().record(held,std::chrono::steady_clock::now()-waiting);
            if(held)break;
            graphics_lock.unlock();
        }
        struct Unlocked {bool previous;~Unlocked(){d3d12_unlocked_call()=previous;}} unlocked_scope{std::exchange(d3d12_unlocked_call(),unlocked)};
        const auto key=resident_context_key(state);const auto thread=threads_.items.find(key);
        if(thread==threads_.items.end() || thread->second.teb!=state.gs_base)return false;
        const bool signal=descriptor.symbol=="Queue.Signal" || descriptor.symbol=="Fence.Signal" || descriptor.symbol=="Fence.SetEventOnCompletion";
        // 已登錄等待（RegisterWait、等待完成封包）的回呼要在全停路徑啟動：Signal／SetEventOnCompletion 可能設定 fence 的完成事件，
        // 只在仍待命的登錄等待正以這些事件為目標時交回全停（與本地 SetEvent 相同的物件判斷）。原本只要有任何登錄項目（含執行緒池
        // 工作項目與計時器，目標為 0）就全部交回，FH6 每次 Queue.Signal 都全停（片頭後每次牆鐘約 2.6 ms）。
        // X64ARM_LOCAL_D3D12_SIGNAL_PRECISE=0 恢復「有任何登錄項目就交回」。
        if(signal && (!registered_waits_.empty() || !wait_completion_packets_.empty())){
            static const bool precise=[] {const auto* value=std::getenv("X64ARM_LOCAL_D3D12_SIGNAL_PRECISE");return !value || std::string_view(value)!="0";}();
            if(!precise)return false;
            std::vector<std::uint64_t> targets;
            for(const auto& [id,wait]:registered_waits_){(void)id;if(wait.target && wait.armed && !wait.active && !wait.ready && !wait.closing)targets.push_back(wait.target);}
            for(const auto& [id,wait]:wait_completion_packets_){(void)id;if(wait.target && wait.phase==WaitCompletionPacketState::Phase::Armed)targets.push_back(wait.target);}
            if(!targets.empty()){
                const auto targeted=[&](std::uint64_t event){
                    const auto object=runtime_.wait_objects.find(event);
                    for(const auto target:targets){
                        if(target==event)return true;
                        const auto other=runtime_.wait_objects.find(target);
                        if(other==runtime_.wait_objects.end())continue;
                        if(detail::same_event_object(object!=runtime_.wait_objects.end()?&object->second:nullptr,event,target,&other->second))return true;
                    }
                    return false;
                };
                if(descriptor.symbol=="Fence.SetEventOnCompletion" && targeted(state.reg(Gpr::R8)))return false;
                if(d3d12_ && d3d12_fence_events_any(*d3d12_,targeted))return false;
            }
        }
        if(descriptor.symbol=="Fence.SetEventOnCompletion" && !state.reg(Gpr::R8))return false; // NULL 事件：停駐呼叫執行緒，走完整路徑。
        // ppTarget 只需持有既有輸出，不會配置物件。身分不完整時在寫入前退回完整路徑。
        if(descriptor.symbol=="Swap.GetFullscreenState" && state.reg(Gpr::R8) && !d3d12_swap_query_local(state.reg(Gpr::Rcx)))return false;
        // 可能需呼叫客體 AddRef／Release 時，在變更資料或參照計數前改走完整服務。
        if(d3d12_ && (symbol.ends_with(".Release") || symbol.ends_with(".SetName") ||
                     symbol.ends_with(".GetPrivateData") || symbol.ends_with(".SetPrivateData")) &&
           d3d12_private_callbacks(*d3d12_,state.reg(Gpr::Rcx),symbol.ends_with(".Release")))return false;
        const auto previous=threads_.current;const auto saved_error=last_error_;
        const GuestAddress error_slot{state.gs_base+0x68};
        const auto entry_error=static_cast<std::uint32_t>(memory.load(error_slot,32));
        struct Restore {
            WindowsServices& self;std::uint64_t previous,current;std::uint32_t error;
            ~Restore(){self.threads_.current=previous;if(current!=previous)self.last_error_=error;}
        } restore{*this,previous,key,saved_error};
        threads_.current=key;last_error_=entry_error;
        entry_runtime_profile::Scope duration(entry_runtime_profile::Kind::Service,state.rip.value,descriptor.symbol);
        // worker 就地呼叫時宿主執行緒沒有自動釋放池，Metal 後端的暫時物件要在返回前釋放。
        detail::AutoreleaseScope release_pool;
        // PSO 的著色器尚未翻譯完成時（已交給背景佇列）交回完整路徑停駐呼叫者，不在持獨占映射鎖時同步翻譯。
        struct LocalCall {~LocalCall(){d3d12_local_call_flag()=false;}} local_call;d3d12_local_call_flag()=true;
        std::optional<std::uint32_t> result;
        try{result=invoke_runtime(state,memory,descriptor);}catch(const D3D12ShaderPending&){return false;}
        if(result)throw std::logic_error("D3D12 本地協調服務意外終止客體");
        if(last_error_!=entry_error)memory.store(error_slot,32,last_error_);
        if(signal)(void)resolve_thread_waits(memory,ThreadWakeScope::Objects);
        ++state.tsc;state.rep_compare={};
        return true;
    }
    // D3D9 裝置方法：D3D9 沒有 worker 版，所有呼叫原本都要全體靜止再由協調者執行（呼叫頻率極高，
    // 占映射一致全停的大宗）。資格見 d3d9_local_eligible：只收純狀態、綁定、Draw 與 Begin／EndScene／Clear，
    // 失去最後綁定的物件延後到下一次完整呼叫銷毀；鎖順序、執行緒身分與 LastError 契約與 D3D11 本地路徑相同。
    // x86 沿用 D3D11 的平行圖形開關。X64ARM_LOCAL_D3D9=0 關閉。
    static const bool local_d3d9=[] {const auto* value=std::getenv("X64ARM_LOCAL_D3D9");return !value || std::string_view(value)!="0";}();
    if(local_d3d9 && (!x86_ || x86_graphics_parallel_enabled()) && (descriptor.family=="internal-d3d9" || (descriptor.family=="d3d9.dll" && descriptor.symbol.starts_with("D3DPERF_")))){
        const std::unique_lock mapping_guard(detail::parallel_mapping_mutex());
        std::unique_lock<GraphicsMutex> graphics_lock(graphics_mutex(),std::defer_lock);lock_graphics(graphics_lock);
        if(!d3d9_local_eligible(state,memory,descriptor))return false;
        const auto key=resident_context_key(state);const auto thread=threads_.items.find(key);
        const auto teb=x86_?state.fs_base:state.gs_base;
        if(thread==threads_.items.end() || thread->second.teb!=teb)return false;
        const auto previous=threads_.current;const auto saved_error=last_error_;
        const GuestAddress error_slot{teb+(x86_?X64ARM_TLS_X86_ERROR_OFFSET:X64ARM_TLS_X64_ERROR_OFFSET)};
        const auto entry_error=static_cast<std::uint32_t>(memory.load(error_slot,32));
        struct Restore {
            WindowsServices& self;std::uint64_t previous,current;std::uint32_t error;
            ~Restore(){self.d3d9_local_call_=false;self.threads_.current=previous;if(current!=previous)self.last_error_=error;}
        } restore{*this,previous,key,saved_error};
        threads_.current=key;last_error_=entry_error;d3d9_local_call_=true;
        entry_runtime_profile::Scope duration(entry_runtime_profile::Kind::Service,state.rip.value,descriptor.symbol);
        const auto result=invoke_runtime(state,memory,descriptor);
        if(result)throw std::logic_error("D3D9 本地協調服務意外終止客體");
        if(last_error_!=entry_error)memory.store(error_slot,32,last_error_);
        ++state.tsc;state.rep_compare={};
        return true;
    }
    // 後續 CFG／GDI／檔案／虛擬記憶體本地路徑仍有各自的 Win64 契約；x86 只放行同步家族（參數經 WindowsCall、寬度依客體指標）。
    // x86 同步家族原本也排除：每個交回協調者的 WaitFor*／SetEvent／ReleaseSemaphore／Sleep 都全停，
    //《Tomb Raider》2013 1080p 4 vCPU 每秒約 2 萬次、平均 20 µs。
    // 2026-11-28 改為預設關閉（X64ARM_X86_LOCAL_SYNC=1 開啟）：本地完成的同步少了排程點，被喚醒而不在 slot 的執行緒要等輪替才上 vCPU。
    // FF XIII 4 vCPU 讀檔後場景交錯四輪：關閉 51.0／46.3 FPS、開啟 42.9／41.3；三國志 VIII（34.5 對 34.4）與 Ys Origin（59.6 對 60.0）無差異。
    // 當初受益的《Tomb Raider》2013 已不在測試機上，無法回測。
    static const bool x86_local_sync=[] {const auto* value=std::getenv("X64ARM_X86_LOCAL_SYNC");return value && std::string_view(value)=="1";}();
    // x86 的 WASAPI 緩衝方法（plain_local_service 的 internal-wasapi 清單：GetCurrentPadding／GetBuffer／ReleaseBuffer 與音訊時鐘）
    // 只改串流狀態與 PCM 佇列，引數經 WindowsCall、不讀 Win64 暫存器，與 Win64 相同在協調者持獨占映射鎖本地完成。它們不是
    // 同步家族，不受上面本地同步的排程點顧慮影響；原本 x86 每次全停（Tales of Zestiria 野外音訊執行緒每秒約 300 次，每次都讓
    // 協調者兼跑的 slot 0 客體與其他 worker 停下）。X64ARM_X86_LOCAL_WASAPI=0 關閉。
    static const bool x86_local_wasapi=[] {const auto* value=std::getenv("X64ARM_X86_LOCAL_WASAPI");return !value || std::string_view(value)!="0";}();
    if(x86_ && x86_local_wasapi && descriptor.family=="internal-wasapi" && plain_local_service(descriptor))
        return run_plain_local(descriptor.symbol,descriptor.family,[&]{return invoke_runtime(state,memory,descriptor);});
    // x86 的 CRT 配置、大小寫轉換與純計算（清單見 x86_local_crt_service）：引數經 WindowsCall，只讀寫參數緩衝區、errno 與 heap 表格，
    // 與 Win64 的 CRT 本地服務相同在協調者持獨占映射鎖完成，不停其他客體；要啟動回呼（new handler、無效參數處理常式）或需要
    // 一致邊界（建立新 chunk、私有 heap 串列）時由 provider 拒絕，還原後走完整路徑。它們不是同步家族，沒有上面的排程點顧慮。
    // Chrome Engine 的 x86 遊戲每秒約 3 千次 realloc、3 千次一般 heap 區塊的 free、2 千次具名 locale 的 _strlwr 原本每次全停，
    // 四個 vCPU 上的其他執行緒每秒被中斷約 8.7 千次。X64ARM_X86_LOCAL_CRT=0 關閉。
    static const bool x86_local_crt=[] {const auto* value=std::getenv("X64ARM_X86_LOCAL_CRT");return !value || std::string_view(value)!="0";}();
    if(x86_ && x86_local_crt && x86_local_crt_service(descriptor))
        return run_plain_local(descriptor.symbol,descriptor.family,[&]{return invoke_runtime(state,memory,descriptor);});
    // 每幀輪詢的小型查詢（清單與開關見 local_query_enabled）。x86 與 Win64 相同：引數經 WindowsCall，不屬同步家族、沒有排程點顧慮。
    // 登錄讀取只收命中已解析快取的一般機碼：快取失效要讀檔時 await_registry_io 在本地模式拒絕；有變更通知、應用程式 hive、交易或
    // 印表機表單監看時每次交易都要同步其他狀態，效能資料的虛擬機碼會啟動收集，一律交回完整路徑。
    const bool registry_query=local_registry_query(descriptor);
    const bool local_query=[&]{
        if(registry_query){
            if(registry_io_busy_ || !registry_notifications_.empty() || !app_hives_.empty() || transactions_ || printer_form_notifications_waiting())return false;
            try{
                const auto root=static_cast<std::uint32_t>(WindowsCall(state,memory,descriptor)(0));
                return root!=0x80000004U && root!=0x80000050U && root!=0x80000060U;
            }catch(...){return false;}
        }
        if(local_process_query(descriptor) || local_locale_query(descriptor) || local_version_query(descriptor))return true;
        if(x86_)return false;
        if(descriptor.family=="user32.dll" && (descriptor.symbol=="SystemParametersInfoW" || descriptor.symbol=="SystemParametersInfoA"))
            return detail::local_query_enabled(8) && local_system_parameter_read(static_cast<std::uint32_t>(state.reg(Gpr::Rcx)));
        return local_window_query(descriptor);
    }();
    if(local_query)return run_plain_local(descriptor.symbol,descriptor.family,[&]{return invoke_runtime(state,memory,descriptor);});
    // LoadLibrary／GetModuleHandle 命中已完成初始化的模組、FreeLibrary 仍有其他參照：只改參照計數，不映射、不執行 DllMain，不必全體靜止。
    // 其他情形（要載入、卸載、回報錯誤、載入鎖由他人持有）由 reference_loaded_module 在改動前拒絕，交回完整路徑。
    if(local_module_reference(descriptor))
        return run_plain_local(descriptor.symbol,descriptor.family,[&]()->std::optional<std::uint32_t>{
            return reference_loaded_module(state,memory,descriptor)?std::nullopt:std::optional<std::uint32_t>{1U};},plain_state_writer && !x86_);
    // GetFileAttributes 家族：逐層解析與中繼資料讀取在取映射鎖前完成（見 prefetch_file_attributes），鎖內只核對權杖沒有變動並寫回結果。
    // 相同條件不成立時（模擬權杖、NtQueryAttributesFile 被改寫、權杖正在變更）照原路徑處理。
    if(detail::local_query_enabled(256) && descriptor.family=="kernel32.dll" && descriptor.symbol.starts_with("GetFileAttributes") &&
       (descriptor.arguments==1 || descriptor.arguments==3)){
        struct PrefetchClear {~PrefetchClear(){detail::file_attributes_prefetch()={};}} prefetch_clear;
        if(prefetch_file_attributes(state,memory,descriptor))
            return run_plain_local(descriptor.symbol,descriptor.family,[&]{return invoke_runtime(state,memory,descriptor);},plain_state_writer && !x86_ && descriptor.arguments==1);
    }
    if(x86_ && !x86_local_sync)return false;
    // RTTI 轉型與時間換算（純計算，只讀客體記憶體、寫回傳值或輸出緩衝區）：worker 沒接手時（FH6 開放世界每秒約 30 次
    // __RTDynamicCast、10 次 _localtime64_s）原本被拒後全停。__RTDynamicCast／__RTCastToVoid 先以與 worker 相同的純計算確認
    // 不必拋例外（參考轉型失敗的 bad_cast、無效 RTTI 的 __non_rtti_object 與記憶體故障交回完整路徑），再由 provider 本地完成；
    // *_s 時間換算只收目的與來源都非 NULL（不會呼叫無效參數處理常式）。X64ARM_LOCAL_PURE_CRT=0 關閉。
    static const bool local_pure_crt=[] {const auto* value=std::getenv("X64ARM_LOCAL_PURE_CRT");return !value || std::string_view(value)!="0";}();
    if(!x86_ && local_pure_crt && descriptor.family=="crt"){
        const auto symbol=descriptor.symbol;bool eligible=false;
        try{
            if(symbol=="__RTDynamicCast"){
                const auto value=rtti_dynamic_cast_x64(memory,state.reg(Gpr::Rcx),state.reg(Gpr::Rdx),state.reg(Gpr::R8),state.reg(Gpr::R9));
                eligible=value && (*value || !state.reg(Gpr::Rcx) || !memory.load(GuestAddress{state.reg(Gpr::Rsp)+0x28},32));
            }else if(symbol=="__RTCastToVoid")eligible=rtti_cast_to_void(memory,state.reg(Gpr::Rcx),false).has_value();
            else if(symbol=="_localtime64_s" || symbol=="_gmtime64_s" || symbol=="localtime_s" || symbol=="gmtime_s" ||
                    symbol=="_localtime32_s" || symbol=="_gmtime32_s")eligible=state.reg(Gpr::Rcx) && state.reg(Gpr::Rdx);
        }catch(...){eligible=false;}
        if(eligible)return run_plain_local(symbol,descriptor.family,[&]{return invoke_runtime(state,memory,descriptor);},plain_state_writer);
    }
    // 執行緒池工作、計時器與等待的建立、提交、設定，以及 QueueUserWorkItem：只改執行緒池狀態，並把工作交給閒置的工作執行緒；
    // 要建立執行緒時由 provider 在改動狀態前拒絕。
    if(local_pool_service(descriptor,state,memory)) // CreateTimerQueueTimer 會寫輸出指標，取完整寫鎖。
        return run_plain_local(descriptor.symbol,descriptor.family,[&]{return invoke_runtime(state,memory,descriptor);},plain_state_writer && descriptor.symbol!="CreateTimerQueueTimer");
    // gui_.regions 只由協調者修改；這裡就是協調者，判定不必持鎖。
    const bool region_delete=!x86_ && descriptor.family=="gdi32.dll" && descriptor.symbol=="DeleteObject" && local_gdi_region_enabled() && gui_.regions.contains(state.reg(Gpr::Rcx));
    // 一般檔案的 SetFilePointer／GetFileSize：與上方固定表的檔案位置查詢同一資格（《古墓奇兵：暗影》載入期間約 1.2 萬次原本每次全停）。
    // 檔案資訊與時間查詢（GetFileInformationByHandle[Ex]／GetFileTime／GetFileType）同樣只讀宿主檔案中繼資料並寫回參數緩衝區，
    // 不阻塞、不啟動回呼、不改映射；目錄、裝置、管線等由 regular_file 排除。FH6 開機每次資產開檔後各查數次
    //（GetFileInformationByHandleEx 約 6 萬次，原本約一半要全停）。X64ARM_LOCAL_FILE_QUERY=0 關閉。
    static const bool local_file_query=[] {const auto* value=std::getenv("X64ARM_LOCAL_FILE_QUERY");return !value || std::string_view(value)!="0";}();
    const bool file_query=local_file_query && (descriptor.symbol=="GetFileInformationByHandleEx" || descriptor.symbol=="GetFileInformationByHandle" ||
        descriptor.symbol=="GetFileTime" || descriptor.symbol=="GetFileType");
    if(!x86_ && local_file_io && descriptor.family=="kernel32.dll" && (descriptor.symbol=="SetFilePointer" || descriptor.symbol=="GetFileSize" || file_query) && regular_file(state.reg(Gpr::Rcx)))
        return run_plain_local(descriptor.symbol,descriptor.family,[&]{return invoke_runtime(state,memory,descriptor);});
    // GetOverlappedResult[Ex]：要求已完成時只核對 handle、讀 OVERLAPPED 並寫回筆數，不必等待也不必推進其他 I/O。以重疊 I/O 讀檔的程式
    // 每次讀取後都要呼叫一次，原本每次全停。X64ARM_LOCAL_OVERLAPPED_RESULT=0 關閉。
    static const bool local_overlapped_result=[] {const auto* value=std::getenv("X64ARM_LOCAL_OVERLAPPED_RESULT");return !value || std::string_view(value)!="0";}();
    if(!x86_ && local_file_io && local_overlapped_result && descriptor.family=="kernel32.dll" &&
       (descriptor.symbol=="GetOverlappedResult" || descriptor.symbol=="GetOverlappedResultEx")){
        const auto file=files_.find(state.reg(Gpr::Rcx));bool finished=false;
        if(file!=files_.end() && !(file->second.metadata.attributes&0x10U))
            try{finished=static_cast<std::uint32_t>(memory.load(GuestAddress{state.reg(Gpr::Rdx)},64))!=0x103U;}catch(...){finished=false;}
        if(finished)return run_plain_local(descriptor.symbol,descriptor.family,[&]{return invoke_runtime(state,memory,descriptor);});
    }
    // NtQueryInformationFile 與上列檔案查詢同一資格（一般磁碟檔案；管道、裝置與目錄交回完整路徑）。X64ARM_LOCAL_NT_OPEN=0 一併關閉。
    static const bool local_nt_file_query=[] {const auto* value=std::getenv("X64ARM_LOCAL_NT_OPEN");return !value || std::string_view(value)!="0";}();
    if(!x86_ && local_nt_file_query && descriptor.family=="ntdll.dll" && descriptor.symbol=="NtQueryInformationFile" && regular_file(state.reg(Gpr::Rcx)))
        return run_plain_local(descriptor.symbol,descriptor.family,[&]{return invoke_runtime(state,memory,descriptor);});
    // NtQuerySystemInformation：只讀本程序狀態、其他程序的快照發布頁與宿主統計，寫回參數緩衝區。防護與遊玩時間統計每秒查詢多次，
    // 原本每次全停，其他程式大量讀寫檔案時一次可以停住全部執行緒數十毫秒以上。程序清單（類別 5）先在取鎖前讀齊各程序的發布頁
    //（鎖內沿用同一份），任何一頁讀不到就交回完整路徑向對方請求；核心模組（11）只有對方正在執行核心驅動時才要往返，由 provider 拒絕。
    // handle 清單（16／64）要停駐呼叫者等回覆，其餘類別牽涉登錄或韌體表，仍走完整路徑。X64ARM_LOCAL_SYSTEM_INFORMATION=0 關閉。
    static const bool local_system_information=[] {const auto* value=std::getenv("X64ARM_LOCAL_SYSTEM_INFORMATION");return !value || std::string_view(value)!="0";}();
    if(!x86_ && local_system_information && descriptor.family=="ntdll.dll" && descriptor.symbol=="NtQuerySystemInformation"){
        const auto kind=static_cast<std::uint32_t>(state.reg(Gpr::Rcx));
        bool eligible=kind==0 || kind==1 || kind==3 || kind==35 || kind==62 || kind==63 || kind==73 || kind==103 || kind==114 || kind==149;
        const detail::ProcessSnapshotReadScope snapshots;
        if((kind==5 && detail::process_snapshot_pages_enabled()) || (kind==11 && runtime_.token_objects.contains(1))){
            std::vector<std::uint32_t> ids;
            eligible=!session_process_ids(ids);
            if(kind==5)
                for(const auto pid:ids){
                    detail::PublishedProcessSnapshot page;
                    if(!eligible || pid==process_id())continue;
                    eligible=detail::read_process_snapshot(mapping_session(),pid,page);
                }
        }
        if(eligible)return run_plain_local(descriptor.symbol,descriptor.family,[&]{return invoke_runtime(state,memory,descriptor);});
        trace_local_refusal(descriptor.symbol,"eligibility",0,kind);
    }
    // NtReadFile／NtWriteFile 的一般磁碟檔案（沒有 APC）：內部的讀寫在宿主端巢狀同步完成（見 invoke_nt_native 的 start），寫回 IOSB 並設
    // 完成事件與檔案 handle 的訊號，在同一把鎖內解析物件等待；與本地 overlapped ReadFile 同一契約。保護層改寫 ntdll 後以直接 syscall
    // 讀寫的遊戲每秒約 150 次，原本每次全停。
    // 重疊管道（沒有 APC）與本地 overlapped 管道讀寫相同：嘗試一次，未完成就排入待命清單回 STATUS_PENDING，完成時解析物件與完成埠兩種等待。
    if(!x86_ && local_file_io && detail::local_query_enabled(32) && descriptor.family=="ntdll.dll" && (descriptor.symbol=="NtReadFile" || descriptor.symbol=="NtWriteFile")){
        const auto file=files_.find(state.reg(Gpr::Rcx));const bool regular=regular_file(state.reg(Gpr::Rcx));
        bool pipe=file!=files_.end() && file->second.pipe && !file->second.serial && !file->second.hid && !(file->second.mode&0x30U) &&
            !(file->second.pipe_mode&1U) && !file->second.pipe->mailslot();
        // 第七參數 Length：[rsp+0x38]。
        if(!pipe && file!=files_.end() && file->second.pipe && (file->second.mode&0x30U))
            try{pipe=sync_pipe_ready(state.reg(Gpr::Rcx),descriptor.symbol=="NtWriteFile",memory.load(GuestAddress{state.reg(Gpr::Rsp)+0x38},32));}catch(...){pipe=false;}
        if(!state.reg(Gpr::R8) && (regular || pipe)){
            local_objects_signaled=pipe || (state.reg(Gpr::Rdx)&~UINT64_C(1))!=0 || !(file->second.mode&0x30U);
            if(pipe)posted_port=0;
            return run_plain_local(descriptor.symbol,descriptor.family,[&]{
                process_io::Scope io_scope(runtime_.io_counters,io_publisher_.get()); // 與完整入口相同計入程序 I/O 統計。
                return invoke_runtime(state,memory,descriptor);
            });
        }
        // 診斷：交回完整路徑的原因（1＝有 APC、2＝不是檔案、4＝管道、8＝同步模式、16＝完成埠、32＝目錄、64＝序列埠／HID／USB）。
        trace_local_refusal(descriptor.symbol,"eligibility",0,(state.reg(Gpr::R8)?1U:0U)|(file==files_.end()?2U:(file->second.pipe?4U:0U)|(file->second.mode&0x30U?8U:0U)|
            (file->second.completion_port?16U:0U)|(file->second.metadata.attributes&0x10U?32U:0U)|(file->second.serial || file->second.hid || file->second.usb?64U:0U)));
    }
    // 未具名的事件／號誌建立：只建安全描述元、配置 handle 並插入本程序的等待物件表，不阻塞、不喚醒、不啟動回呼、不改映射；
    // worker 上讀寫等待物件表的服務都持共用映射鎖，與本地流程的獨占鎖互斥。具名物件要查跨程序命名空間（可能掃描具名物件），
    // 留在完整路徑。FH6 開機約 1.75 萬次 CreateEventA、1.4 千次 CreateSemaphoreA 原本每次全停。X64ARM_LOCAL_SYNC_CREATE=0 關閉。
    static const bool local_sync_create=[] {const auto* value=std::getenv("X64ARM_LOCAL_SYNC_CREATE");return !value || std::string_view(value)!="0";}();
    if(!x86_ && local_sync_create && descriptor.family=="kernel32.dll"){
        const auto symbol=descriptor.symbol;
        const bool event=symbol=="CreateEventA" || symbol=="CreateEventW",event_ex=symbol=="CreateEventExA" || symbol=="CreateEventExW";
        const bool semaphore=symbol=="CreateSemaphoreA" || symbol=="CreateSemaphoreW" || symbol=="CreateSemaphoreExA" || symbol=="CreateSemaphoreExW";
        if(((event || semaphore) && !state.reg(Gpr::R9)) || (event_ex && !state.reg(Gpr::Rdx)))
            return run_plain_local(symbol,descriptor.family,[&]{return invoke_runtime(state,memory,descriptor);},plain_state_writer);
    }
    // IoRing：Build*／Pop／查詢只讀寫本程序的環（只由協調者存取）與參數緩衝區；SubmitIoRing 在返回前同步完成定位讀寫（讀取的宿主
    // 部分先在鎖外完成，見 ioring_submit_prefetch；其餘與本地 ReadFile 相同不改映射），再觸發完成事件並替等待者完成呼叫。要寫回儲存裝置的作業（FlushFileBuffers 經客體入口）、共用事件、執行緒池登記等待
    // 與持互斥鎖的提交者交回完整路徑。提交者多半是代其他執行緒送出請求的 I/O 執行緒：每次全停都會重選平行集合，把剛送出請求、
    // 還在登記狀態的執行緒擠下 vCPU，讀取完成反而先被處理。X64ARM_LOCAL_IORING=0 關閉。
    static const bool local_ioring=[] {const auto* value=std::getenv("X64ARM_LOCAL_IORING");return !value || std::string_view(value)!="0";}();
    if(!x86_ && local_ioring && descriptor.family=="kernel32.dll" && descriptor.symbol.find("IoRing")!=std::string_view::npos){
        const auto symbol=descriptor.symbol;const auto key=resident_context_key(state);
        const auto submission=[&]{
            const auto ring=io_rings_.find(state.reg(Gpr::Rcx));if(ring==io_rings_.end())return true; // 參數錯誤由 provider 回報。
            {
                const std::lock_guard pending(file_read_prefetch::ring_mutex()); // worker 上的預讀會取走佇列前段。
                for(const auto& entry:ring->second.pending)if(entry.op==6 || (entry.op==5 && (entry.flags&1U)))return false;
            }
            // 有執行緒在執行中被擠下 vCPU：完成通知送出前要先讓它們回來（見 detail::keep_request_thread），需要重選平行集合。
            {
                std::unique_lock<std::mutex> lock;const auto& index=resident_thread_index(lock);
                for(const auto& [id,other]:index.live){(void)id;if(other->status==ThreadStatus::Runnable && !other->suspended && other->interrupted())return false;}
            }
            const auto handle=ring->second.event;if(!handle)return true;
            const auto event=runtime_.wait_objects.find(handle);if(event==runtime_.wait_objects.end())return true;
            const auto& object=event->second;
            if(object.kind!=WaitObject::Kind::Event || object.shared_event || !(object.access&2U) || owns_local_mutex(key))return false;
            const auto same_object=[&](std::uint64_t other){return detail::matches_event_handle(runtime_.wait_objects,object,handle,other);};
            for(const auto& [id,wait]:registered_waits_){(void)id;if(same_object(wait.target))return false;}
            for(const auto& [id,wait]:wait_completion_packets_){(void)id;if(wait.phase==WaitCompletionPacketState::Phase::Armed && same_object(wait.target))return false;}
            // 前一次設定還有等待者沒取走：兩次設定要各放行一次，由完整路徑先解析。
            if(!object.manual_reset && object.signaled()){
                std::unique_lock<std::mutex> lock;const auto& index=resident_thread_index(lock);
                for(const auto& [id,other]:index.live){
                    (void)id;
                    if(other->status==ThreadStatus::Waiting && std::any_of(other->wait.handles.begin(),other->wait.handles.end(),same_object))return false;
                }
            }
            return true;
        };
        if(symbol!="SubmitIoRing"){
            // 只有完成項目寫入呼叫者的緩衝區；不在寫入時複製頁上就不改映射，可用狀態寫鎖。
            const auto output=state.reg(Gpr::Rdx);
            const bool state_only=symbol.starts_with("Build") || (symbol=="PopIoRingCompletion" && output &&
                !memory.is_copy_on_write(GuestAddress{output}) && !memory.is_copy_on_write(GuestAddress{output+23}));
            return run_plain_local(symbol,descriptor.family,[&]{return invoke_runtime(state,memory,descriptor);},plain_state_writer && state_only);
        }
        // 呼叫者在協調者的 slot 上執行時沒有經過 worker：同樣先在映射鎖外完成宿主讀取，不在獨占鎖下等磁碟。
        if(file_read_prefetch::ring_enabled()){
            std::shared_lock reading{detail::parallel_mapping_mutex()};
            try{ioring_submit_prefetch(state,memory,reading);}
            catch(const MemoryFault&){}catch(const HostCallFault&){}catch(const std::bad_alloc&){}
        }
        if(!submission())return false;
        local_objects_signaled=true;
        if(!run_plain_local(symbol,descriptor.family,[&]{
            process_io::Scope io_scope(runtime_.io_counters,io_publisher_.get()); // 與完整入口相同計入程序 I/O 統計。
            return invoke_runtime(state,memory,descriptor);
        }))return false;
        // 交出完成通知的提交者短暫保住 vCPU，與 SetEvent 相同。
        if(const auto caller=threads_.items.find(key);caller!=threads_.items.end())caller->second.wake_grant_ticks=detail::monotonic_ticks();
        return true;
    }
    // OpenGL 沒有 worker 版：遊戲執行緒在 worker slot 時每個 GL 呼叫原本都要全體靜止（MonoGame 每幀上千次，Stardew Valley 4 vCPU
    // 每秒約 5.8 萬次全停）。context 只由目前執行緒使用，服務只讀寫參數緩衝區與後端狀態，在協調者持獨占映射鎖本地執行；
    // context 建立／刪除／切換、共用清單與狀態複製（改寫執行緒與 context 對應）以及 wglUseFont*（GDI 字型）留在完整路徑。
    // 回呼、例外與終止由 run_plain_local 還原後交回完整路徑。X64ARM_LOCAL_OPENGL=0 關閉。
    static const bool local_opengl=[] {const auto* value=std::getenv("X64ARM_LOCAL_OPENGL");return !value || std::string_view(value)!="0";}();
    if(local_opengl && !x86_ && descriptor.family=="opengl32.dll"){
        const auto symbol=descriptor.symbol;
        const bool context_change=symbol.starts_with("wglCreate") || symbol=="wglDeleteContext" || symbol=="wglMakeCurrent" || symbol=="wglShareLists" ||
            symbol=="wglCopyContext" || symbol.starts_with("wglUseFont");
        const bool client_wait=symbol=="glClientWaitSync" && state.reg(Gpr::R8)!=0;
        if(!context_change && !client_wait)return run_plain_local(symbol,descriptor.family,[&]{return invoke_runtime(state,memory,descriptor);});
    }
    if(!x86_ && descriptor.family=="internal-dwrite" && dwrite_local_eligible(state,descriptor.symbol))
        return run_plain_local(descriptor.symbol,descriptor.family,[&]{return invoke_runtime(state,memory,descriptor);});
    if(!x86_ && descriptor.family=="kernel32.dll" && descriptor.symbol=="PostQueuedCompletionStatus")posted_port=state.reg(Gpr::Rcx);
    if(region_delete || (!x86_ && plain_local_service(descriptor)))
        return run_plain_local(descriptor.symbol,descriptor.family,[&]{
            // 完整入口前後各觀察一次 GUI 資源尖峰；區域改走本地後，建立又刪除仍要反映在 GR_GDIOBJECTS_PEAK。
            const bool gdi=descriptor.family=="gdi32.dll";
            if(gdi)gui_.observe_resources();
            const auto result=invoke_runtime(state,memory,descriptor);
            if(gdi)gui_.observe_resources();
            return result;
        });
    // 虛擬記憶體家族沿用同一個 provider；不重新實作配置、權限、錯誤或撤銷語義。
    // 跨程序操作可能等待另一個程序，保留完整服務邊界。
    // 直接 syscall 的 NtSetEvent／NtResetEvent：與 kernel32 SetEvent／ResetEvent 共用下方本地流程（同一事件物件、存取權、已登錄等待與喚醒判斷），
    // 只差回傳 NTSTATUS、寫回可選的先前狀態（NT 版只收事件物件）。FH6 保護層片頭後每秒數百次，原本每次結束平行批次。
    // X64ARM_LOCAL_NT_EVENT=0 關閉（X64ARM_LOCAL_SYNC_SERVICE=0 一併關閉）。
    static const bool local_nt_event=[] {const auto* value=std::getenv("X64ARM_LOCAL_NT_EVENT");return !value || std::string_view(value)!="0";}();
    static const bool local_sync_enabled=[] {const auto* value=std::getenv("X64ARM_LOCAL_SYNC_SERVICE");return !value || std::string_view(value)!="0";}();
    const bool nt_event=!x86_ && local_nt_event && local_sync_enabled && descriptor.family=="ntdll.dll" &&
        (descriptor.symbol=="NtSetEvent" || descriptor.symbol=="NtResetEvent");
    // 直接 syscall 的 NtWaitForSingleObject(handle, alertable, timeout*)：完整路徑把 100 ns 逾時換成毫秒後交給 WaitForSingleObjectEx，
    // 回傳值即 NTSTATUS（0／0x80／0x102 與 WAIT_* 相同）。已就緒或逾時為 0（含已過的絕對時間）時共用下方的就緒判斷與消耗；
    // 需要阻塞、無效 handle、權限或讀不到逾時一律交回完整路徑。FH6 保護層片頭後每秒數十次。X64ARM_LOCAL_NT_WAIT=0 關閉。
    static const bool local_nt_wait=[] {const auto* value=std::getenv("X64ARM_LOCAL_NT_WAIT");return !value || std::string_view(value)!="0";}();
    const bool nt_wait=!x86_ && local_nt_wait && local_sync_enabled && descriptor.family=="ntdll.dll" && descriptor.symbol=="NtWaitForSingleObject";
    const auto symbol=nt_event || nt_wait?descriptor.symbol.substr(2):descriptor.symbol;
    // NT 逾時：NULL＝無限（視為非 0）；負值為相對時間、正值為絕對時間（已過即 0）。讀不到時回 nullopt 交回完整路徑。
    const auto nt_timeout_nonzero=[&](std::uint64_t pointer)->std::optional<bool>{
        if(!pointer)return true;
        std::uint64_t value=0;
        try{value=memory.load(GuestAddress{pointer},64);}catch(...){return std::nullopt;}
        if(value>>63)return true;
        return value>runtime_.system_filetime();
    };
    // 同步家族中不必切換客體執行緒的情況：已就緒或逾時為 0 的物件等待、SetEvent（有等待者時本地喚醒）、ResetEvent，
    // 以及每個 runnable 都已有 vCPU 時的 Sleep(0)／SwitchToThread。沿用排程器 resolve_thread_waits 的就緒判斷與
    // 消耗（wait_ready／acquire_wait_object），在其他 worker 繼續執行時本地完成；需要阻塞、讓出 vCPU（worker slot
    // 另由 resident_block_service 單槽換手）、APC、多 handle 的跨程序共用物件或任何錯誤回報，一律在未改狀態前交回全停路徑。獨占映射鎖讓 worker 上的臨界區
    // 服務不會同時讀執行緒表。X64ARM_LOCAL_SYNC_SERVICE=0 關閉。
    static const bool local_sync=[] {const auto* value=std::getenv("X64ARM_LOCAL_SYNC_SERVICE");return !value || std::string_view(value)!="0";}();
    const bool wait_service=symbol=="WaitForSingleObject" || symbol=="WaitForSingleObjectEx" ||
        symbol=="WaitForMultipleObjects" || symbol=="WaitForMultipleObjectsEx";
    if(local_sync && (descriptor.family=="kernel32.dll" || nt_event || nt_wait) &&
       (wait_service || symbol=="SetEvent" || symbol=="ResetEvent" || symbol=="ReleaseSemaphore" || symbol=="ReleaseMutex" || symbol=="SwitchToThread" || symbol=="Sleep")){
        mutex_wake_handoff_=nullptr;
        // 可執行總數不超過 vCPU 數，仍可能有多條執行緒只能使用同一個處理器。
        // worker 已判斷需要交接。這一層沒有 active 集合，不能用總數否決讓出。
        // 交由 resident_block_service 以實際槽位、親和性及優先序決定，不能換手時交回完整排程。
        if(symbol=="SwitchToThread" || (symbol=="Sleep" && !trace))return false;
        const auto key=resident_context_key(state);const auto thread=threads_.items.find(key);
        if(thread==threads_.items.end() || thread->second.teb!=(x86_?state.fs_base:state.gs_base))return false;
        const std::uint8_t pointer_bits=x86_?32:64;
        // 預檢參數：x64 在暫存器；x86 在堆疊（經 WindowsCall 驗證框架可讀）。
        std::optional<WindowsCall> early_call;
        if(x86_){try{early_call.emplace(state,memory,descriptor);}catch(...){return false;}}
        const auto early=[&](unsigned i)->std::uint64_t{return x86_?(*early_call)(i):i==0?state.reg(Gpr::Rcx):state.reg(Gpr::Rdx);};
        const auto refuse_wait=[&](CoordinatedTrace::WaitReason reason){if(trace)coordinated_trace().refuse_wait(reason);return false;};
        if(symbol=="Sleep")return static_cast<std::uint32_t>(early(0))?refuse_wait(CoordinatedTrace::Sleeping):false;
        // 必須阻塞的呼叫（尚未就緒且有逾時的單一物件等待）這裡不會完成，核心隨後呼叫 resident_block_service，在它自己的獨占鎖下
        // 重新核對並登記等待。先不取獨占鎖就回報，省下一次讀者排空（33 號遠征隊 200 秒約 51 萬次）。等待表與物件表只由協調者修改，worker
        // 只以原子操作改訊號（與 resident_resolve_waits_pending 相同的前提）；讀到過時的「未就緒」時，換手路徑重查後交回完整路徑。
        // 參數都在暫存器，不讀客體記憶體。X64ARM_LOCAL_BLOCK_PRECHECK=0 關閉。
        static const bool block_precheck=[] {const auto* value=std::getenv("X64ARM_LOCAL_BLOCK_PRECHECK");return !value || std::string_view(value)!="0";}();
        if(block_precheck){
            // NULL handle 不必取獨占鎖就知道這裡處理不了；核心接著呼叫 resident_block_service 回 WAIT_FAILED 並讓出。
            if(symbol=="WaitForSingleObject" && !early(0))return refuse_wait(CoordinatedTrace::OtherHandle);
            // NT 版的逾時在第三個參數（R8）指向的 LARGE_INTEGER；讀不到時交回完整路徑回報存取違規。
            std::optional<bool> nt_nonzero;
            if(nt_wait){nt_nonzero=nt_timeout_nonzero(state.reg(Gpr::R8));if(!nt_nonzero)return false;}
            if((symbol=="WaitForSingleObject" || symbol=="WaitForSingleObjectEx") && (nt_wait?*nt_nonzero:static_cast<std::uint32_t>(early(1))!=0)){
                if(resident_file_wait_pending(early(0)))return refuse_wait(CoordinatedTrace::MustBlock);
                const auto object=runtime_.wait_objects.find(early(0));
                if(object!=runtime_.wait_objects.end() && (object->second.access&0x100000)){
                    // 共用 event 只讀原子訊號，與 wait_may_be_ready 相同不取命名空間鎖；共用 mutex 須在鎖下判斷，走下方一般流程。
                    static const std::vector<std::uint64_t> single;
                    const auto& signal=runtime_.wait_state(object->second);
                    const bool blocked=runtime_.wait_lock_descriptor(object->second)<0?!runtime_.wait_ready(object->second,single,false,key):
                        signal.shared_event && !signal.signaled();
                    if(blocked)return refuse_wait(CoordinatedTrace::MustBlock);
                }
            }
        }
        // 狀態寫者不排空圖形讀者，不可私有化寫入時複製頁：NtSetEvent／NtResetEvent 的 PreviousState（第二參數）與
        // ReleaseSemaphore 的前一計數（第三參數）指向寫入時複製頁時改取完整寫鎖。x86 參數在堆疊，沿用上方已讀好的 early_call。
        const auto output_copy_on_write=[&]() noexcept -> bool {
            const unsigned index=nt_event?1U:symbol=="ReleaseSemaphore"?2U:0U;
            if(!index)return false;
            try{
                const auto pointer=x86_?(*early_call)(index):index==1?state.reg(Gpr::Rdx):state.reg(Gpr::R8);
                return pointer && (memory.is_copy_on_write(GuestAddress{pointer}) || memory.is_copy_on_write(GuestAddress{pointer+3}));
            }catch(...){return true;}
        };
        // 跨程序（具名）事件的 SetEvent／NtSetEvent：本程序沒有執行緒在等同一個共享物件（依 SharedEvent::same_object 的身分比對）、
        // 也沒有執行緒池登記等待或等待完成封包時，只需設定共享訊號並通知其他程序，等同另一個程序設定它（worker 端的取用在命名空間鎖下
        // 進行，之後才開始的等待由 resident_block_service 在鎖下重新核對就緒），不必取狀態寫鎖、不必走物件範圍喚醒。等待表、物件表與
        // 登記表只由協調者修改，鎖外可讀。FH6 保護層每秒約 2000 次 NtSetEvent，原本每次約 29 µs 且期間擋住 worker 服務。
        // X64ARM_LOCAL_SHARED_SET_UNLOCKED=0 關閉。
        static const bool shared_set_unlocked=[] {const auto* value=std::getenv("X64ARM_LOCAL_SHARED_SET_UNLOCKED");return !value || std::string_view(value)!="0";}();
        if(shared_set_unlocked && !x86_ && symbol=="SetEvent"){
            const auto handle=early(0);
            const auto found=runtime_.wait_objects.find(handle);
            static const bool local_shared_event=[] {const auto* value=std::getenv("X64ARM_LOCAL_SHARED_EVENT");return !value || std::string_view(value)!="0";}();
            if(found!=runtime_.wait_objects.end() && found->second.shared_event && local_shared_event && (found->second.access&2U) &&
               found->second.kind==WaitObject::Kind::Event && !output_copy_on_write()){
                const auto& target=*found->second.shared_event;
                const auto same_object=[&](std::uint64_t other_handle){
                    if(other_handle==handle)return true;
                    const auto other=runtime_.wait_objects.find(other_handle);
                    return other!=runtime_.wait_objects.end() && other->second.shared_event && other->second.shared_event->same_object(target);
                };
                bool busy=false;
                for(const auto& [id,other]:live_items()){
                    (void)id;if(other.status!=ThreadStatus::Waiting)continue;
                    if(std::any_of(other.wait.handles.begin(),other.wait.handles.end(),same_object)){busy=true;break;}
                }
                for(const auto& [id,wait]:registered_waits_){(void)id;if(!busy && same_object(wait.target))busy=true;}
                if(!busy && threadpool_wait_targets(same_object))busy=true;
                for(const auto& [id,wait]:wait_completion_packets_){(void)id;if(!busy && wait.phase==WaitCompletionPacketState::Phase::Armed && same_object(wait.target))busy=true;}
                const auto previous_pointer=nt_event?early(1):0;
                if(!busy && previous_pointer)try{memory.check(GuestAddress{previous_pointer},4,Access::Write);}catch(...){busy=true;}
                if(!busy){
                    const WindowsCall arg(state,memory,descriptor);
                    const bool previous=found->second.signaled();
                    found->second.set_signal(true);
                    std::uint64_t value=1;
                    if(nt_event){if(previous_pointer)memory.store(GuestAddress{previous_pointer},32,previous?1U:0U);value=0;thread->second.last_native_status=0;}
                    trace_event_operation('S',handle,key,memory.load(GuestAddress{state.reg(Gpr::Rsp)},pointer_bits));
                    thread->second.wake_grant_ticks=detail::monotonic_ticks();
                    arg.return_to(state,value);
                    ++state.tsc;state.rep_compare={};
                    return true;
                }
            }
        }
        // 等待登記與物件身分只由協調者改變。先查等待者，讓 worker 服務不必等整張表掃完。
        // 不在這裡讀訊號或計數，這些值仍須在寫鎖內重查。x86 的堆疊參數沿用鎖內查詢。
        const auto has_waiters=[&](const auto& matches){
            std::unique_lock<std::mutex> lock;
            const auto& index=resident_thread_index(lock);
            for(const auto& [id,other]:index.live){
                (void)id;
                if(other->status==ThreadStatus::Waiting && std::any_of(other->wait.handles.begin(),other->wait.handles.end(),matches))return true;
            }
            return false;
        };
        bool waiting=false;
        if(!x86_ && (symbol=="SetEvent" || symbol=="ReleaseSemaphore")){
            const auto handle=early(0);
            if(const auto found=runtime_.wait_objects.find(handle);found!=runtime_.wait_objects.end()){
                if(symbol=="SetEvent")waiting=has_waiters([&](auto other){return detail::matches_event_handle(runtime_.wait_objects,found->second,handle,other);});
                else waiting=has_waiters(detail::semaphore_waiter_matcher(runtime_.wait_objects,found->second,handle));
            }
        }
        // 與 worker 共用通知延後機制。訊號和本程序的等待解析一同提交，跨程序喚醒在放開寫鎖後送出。
        const SharedWakeDeferral wake_deferral;
        const detail::ParallelMappingLock::StateWriter mapping_guard{detail::parallel_mapping_mutex(),output_copy_on_write()};
        entry_runtime_profile::Scope duration(entry_runtime_profile::Kind::Service,state.rip.value,symbol);
        const WindowsCall arg(state,memory,descriptor);
        std::uint64_t value=0;
        if(symbol=="SetEvent" || symbol=="ResetEvent"){
            // 診斷：X64ARM_TRACE_COORDINATED 或 X64ARM_TRACE_LOCAL_EVENT 時依原因統計交回完整路徑的次數（次數為 2 的冪時印出）。
            static const bool trace_event=trace || std::getenv("X64ARM_TRACE_LOCAL_EVENT")!=nullptr;
            static std::array<std::atomic<std::uint64_t>,10> event_refused{};
            const auto refuse_event=[&](unsigned reason){
                if(trace_event){const auto hits=event_refused[reason].fetch_add(1,std::memory_order_relaxed)+1;
                    if(!(hits&(hits-1)))std::fprintf(stderr,"[coordinated_event] %.*s%s reason=%u(0無物件 1共用 2權限 3型別 4不本地喚醒 5已登錄等待 6等待封包 7持鎖換手 8非事件 9先前狀態不可寫) hits=%llu handle=0x%llx\n",
                        static_cast<int>(symbol.size()),symbol.data(),nt_event?"(NT)":"",reason,static_cast<unsigned long long>(hits),static_cast<unsigned long long>(arg(0)));}
                return false;
            };
            const auto found=runtime_.wait_objects.find(arg(0));
            if(found==runtime_.wait_objects.end())return refuse_event(0);
            // 跨程序共用（具名）事件：SharedEvent::set 自己在命名空間鎖下改訊號並通知其他程序，與完整路徑的 set_signal 相同；
            // 本程序的等待者照下方物件範圍喚醒。完整路徑對共用事件不做持鎖換手，這裡相同。
            // FH6 經保護層轉送的 Steam IPC 事件每秒上千次原本都結束平行批次。X64ARM_LOCAL_SHARED_EVENT=0 交回完整路徑。
            static const bool local_shared_event=[] {const auto* value=std::getenv("X64ARM_LOCAL_SHARED_EVENT");return !value || std::string_view(value)!="0";}();
            const bool shared=static_cast<bool>(found->second.shared_event);
            if(shared && !local_shared_event)return refuse_event(1);
            if(!(found->second.access&2U))return refuse_event(2);
            if(found->second.kind!=WaitObject::Kind::Event && found->second.kind!=WaitObject::Kind::MemoryResource)return refuse_event(3);
            bool waiters=false,callbacks=false; // callbacks：登錄等待或執行緒池等待以此事件為目標，發訊後就地派送。
            if(symbol=="SetEvent"){
                // 同一物件（同 handle、共用狀態身分或同一跨程序 event）有等待者時，設訊號後在獨占鎖下以物件範圍
                // 喚醒（與排程的 wake_threads 相同的就緒判斷與消耗）；被喚醒者等下一次重選取得 vCPU，呼叫者不讓出。
                // 執行緒池的已登錄等待仍交給全停路徑（回呼在 worker 執行緒啟動）。X64ARM_LOCAL_SET_EVENT_WAKE=0 恢復全停。
                static const bool local_wake=[] {const auto* value=std::getenv("X64ARM_LOCAL_SET_EVENT_WAKE");return !value || std::string_view(value)!="0";}();
                // 同一物件的判斷與 worker 路徑共用 detail::same_event_object（共用事件比對共用檔身分，不再把任何共用事件都算進來）。
                const auto target=arg(0);
                const auto same_object=[&](std::uint64_t handle){return detail::matches_event_handle(runtime_.wait_objects,found->second,target,handle);};
                waiters=x86_?has_waiters(same_object):waiting;
                if(waiters && !local_wake)return refuse_event(4);
                for(const auto& [id,wait]:registered_waits_){(void)id;if(same_object(wait.target)){callbacks=true;break;}}
                if(!callbacks)callbacks=threadpool_wait_targets(same_object);
                if(callbacks && !local_signal_callbacks())return refuse_event(5);
                for(const auto& [id,wait]:wait_completion_packets_){(void)id;if(wait.phase==WaitCompletionPacketState::Phase::Armed && same_object(wait.target))return refuse_event(6);}
                // 持互斥鎖時喚醒等待者：Windows 的喚醒加權讓被喚醒者先跑，它若要同一把鎖就排進等待清單，釋放時直接交接。呼叫者不讓出時，
                // 第三條執行緒可能搶先取得鎖、再持鎖等只有被喚醒者會發出的通知（咲稻姬讀檔死結）。不持鎖的 SetEvent 維持不讓出。
                // 交給 resident_block_service 換手（不全停）；X64ARM_MUTEX_WAKE_HANDOFF=0 關閉。
                static const bool wake_handoff=[] {const auto* value=std::getenv("X64ARM_MUTEX_WAKE_HANDOFF");return !value || std::string_view(value)!="0";}();
                // NT 版從 syscall 續行點進來，核心不為它安排換手：直接交回完整路徑。
                if(waiters && wake_handoff && !shared && owns_local_mutex(key)){if(!nt_event)mutex_wake_handoff_=&state;return refuse_event(7);}
            }
            // NT 版：只收事件物件（其他型別回 STATUS_OBJECT_TYPE_MISMATCH 留給完整路徑），先前狀態的輸出位址先核對可寫，
            // 改訊號後才不會因寫回故障而留下半套結果。
            bool previous=false;
            if(nt_event){
                if(found->second.kind!=WaitObject::Kind::Event)return refuse_event(8);
                if(arg(1))try{memory.check(GuestAddress{arg(1)},4,Access::Write);}catch(...){return refuse_event(9);}
                previous=found->second.signaled();
            }
            // 與完整路徑相同：前一次設定還沒被等待者取走時先解析，兩次設定各放行一次。
            if(waiters && !shared && !found->second.manual_reset && found->second.signaled())(void)resolve_thread_waits(memory,ThreadWakeScope::Objects);
            found->second.set_signal(symbol=="SetEvent");value=1;
            if(nt_event){if(arg(1))memory.store(GuestAddress{arg(1)},32,previous?1U:0U);value=0;thread->second.last_native_status=0;}
            trace_event_operation(symbol=="SetEvent"?'S':'R',arg(0),key,memory.load(GuestAddress{state.reg(Gpr::Rsp)},pointer_bits));
            if(waiters)(void)resolve_thread_waits(memory,ThreadWakeScope::Objects);
            if(callbacks)dispatch_signaled_callbacks(memory);
            // 發出訊號（交出工作）的呼叫者短暫保住 vCPU，不在送出後立刻被搶占或重選擠下（見 resident_preempt_plan）。
            if(symbol=="SetEvent")thread->second.wake_grant_ticks=detail::monotonic_ticks();
        }else if(symbol=="ReleaseMutex"){
            // 本程序互斥鎖的無競爭釋放不需全停（取得已在本地路徑）。
            // 共用命名空間物件、錯誤回報與執行緒池已登錄等待交回完整路徑。X64ARM_LOCAL_RELEASE_MUTEX=0 關閉。
            static const bool local_release=[] {const auto* value=std::getenv("X64ARM_LOCAL_RELEASE_MUTEX");return !value || std::string_view(value)!="0";}();
            if(!local_release)return false;
            // 診斷：X64ARM_TRACE_COORDINATED 時統計交回完整路徑的原因（0非互斥鎖 1共用 2擁有者或遞迴不符 3已登錄等待 4等待封包 5有等待者）。
            static std::array<std::atomic<std::uint64_t>,6> mutex_refused{};
            const auto refuse_mutex=[&](unsigned reason){if(trace){const auto hits=mutex_refused[reason].fetch_add(1,std::memory_order_relaxed)+1;if(hits==1 || !(hits&0xffffU))std::fprintf(stderr,"[coordinated_mutex] reason=%u(0非互斥鎖 1共用 2擁有者或遞迴 3已登錄等待 4等待封包 5有等待者) hits=%llu handle=0x%llx\n",reason,static_cast<unsigned long long>(hits),static_cast<unsigned long long>(arg(0)));}return false;};
            const auto found=runtime_.wait_objects.find(arg(0));
            if(found==runtime_.wait_objects.end() || found->second.kind!=WaitObject::Kind::Mutex)return refuse_mutex(0);
            auto& mutex=runtime_.mutex_objects.at(found->second.mutex);
            // 未持有就釋放（ERROR_NOT_OWNER 等）：完整路徑只回 FALSE 並設錯誤碼，沒有其他副作用；在本地以相同結果完成，不必全停。
            // 仁王每幀約 29 次對未持有的互斥鎖呼叫 ReleaseMutex，原本每次全停約 140 µs（每幀 4.1 ms）。
            // X64ARM_LOCAL_RELEASE_NOT_OWNER=0 交回完整路徑。
            static const bool local_not_owner=[] {const auto* setting=std::getenv("X64ARM_LOCAL_RELEASE_NOT_OWNER");return !setting || std::string_view(setting)!="0";}();
            const auto report_error=[&](std::uint32_t error){
                memory.store(GuestAddress{x86_?state.fs_base+0x34:state.gs_base+0x68},32,error);if(key==threads_.current)last_error_=error;value=0;
            };
            const auto same_mutex=[&](std::uint64_t handle){
                const auto other=runtime_.wait_objects.find(handle);
                return other!=runtime_.wait_objects.end() && other->second.kind==WaitObject::Kind::Mutex && other->second.mutex==found->second.mutex;
            };
            for(const auto& [id,wait]:registered_waits_){(void)id;if(same_mutex(wait.target))return refuse_mutex(3);}
            for(const auto& [id,wait]:wait_completion_packets_){(void)id;if(wait.phase==WaitCompletionPacketState::Phase::Armed && same_mutex(wait.target))return refuse_mutex(4);}
            // 共用（具名、跨程序）互斥鎖交回完整路徑。11-21 曾在這裡於命名空間鎖下 release_locked（FF XIII 每秒約 4400 次），但跨程序
            // 互斥鎖以 flock 實作、沒有釋放時交給等待者的公平交接，本地快速釋放後呼叫者立刻重取，Steam 端等待者搶不到，遊戲等 IPC 回覆
            // 停頓數秒（2 vCPU 卡住、4 vCPU 最長幀 3.2 秒）。要做需先補跨程序的交接公平性。
            // 11-22：共用狀態加了「最近有人探查而拿不到」的時戳（SharedMutex::wanted_recently，任何程序的等待預檢與鎖下探查都會更新）。
            // 最近 20 ms 內沒有人要這把鎖、本程序也沒有等待者時，在命名空間鎖下本地釋放；有人在等就照舊走完整路徑把時間讓出來，
            // 對方最慢在下一輪探查後取得。FINAL FANTASY XIII 的 Steam IPC 每秒約 6 千次釋放原本全走完整排程。
            // X64ARM_LOCAL_SHARED_MUTEX_RELEASE=0 關閉。
            if(mutex.shared){
                static const bool shared_release=[] {const auto* value=std::getenv("X64ARM_LOCAL_SHARED_MUTEX_RELEASE");return !value || std::string_view(value)!="0";}();
                if(!shared_release || mutex.shared->wanted_recently(UINT64_C(20'000'000)))return refuse_mutex(1);
                if(mutex_has_waiters(found->second.mutex))return refuse_mutex(5);
                std::uint32_t release_error=0;
                {
                    SharedEventLock lock(mutex.shared->lock_descriptor());
                    release_error=mutex.shared->release_locked(key);
                }
                if(release_error){if(!local_not_owner)return refuse_mutex(2);report_error(release_error);}
                else{
                value=1;
                trace_event_operation('M',arg(0),key,memory.load(GuestAddress{state.reg(Gpr::Rsp)},pointer_bits));
                }
            }else if(mutex.owner!=key || !mutex.recursion){
                if(!local_not_owner)return refuse_mutex(2);
                report_error(288);
            }else{
                // 交接給等待者會改變 runnable 集合，協調者要重算期限：有等待者時交回完整路徑。
                if(mutex.recursion==1 && mutex_has_waiters(found->second.mutex))return refuse_mutex(5);
                value=1;
                if(!--mutex.recursion)mutex.owner=0;
                trace_event_operation('M',arg(0),key,memory.load(GuestAddress{state.reg(Gpr::Rsp)},pointer_bits));
            }
        }else if(symbol=="ReleaseSemaphore"){
            // 與 provider 相同的計數與上限；錯誤回報、共用命名空間物件與執行緒池已登錄等待交回完整路徑。
            // 有等待者時在同一獨占鎖下以物件範圍喚醒（被喚醒者等下一次重選或停駐 slot 原地續跑）。X64ARM_LOCAL_SEMAPHORE=0 關閉。
            static const bool local_semaphore=[] {const auto* value=std::getenv("X64ARM_LOCAL_SEMAPHORE");return !value || std::string_view(value)!="0";}();
            if(!local_semaphore)return false;
            const auto found=runtime_.wait_objects.find(arg(0));
            if(found==runtime_.wait_objects.end() || found->second.kind!=WaitObject::Kind::Semaphore || !(found->second.access&2U))return false;
            auto& object=runtime_.wait_state(found->second);
            // 具名（跨程序共用）號誌：SharedEvent::release 自己在命名空間鎖下加計數並喚醒其他程序，與完整路徑相同，
            // 不必為此全停（P4G 每秒數百次）。X64ARM_LOCAL_SHARED_SEMAPHORE=0 交回完整路徑。
            static const bool local_shared_semaphore=[] {const auto* value=std::getenv("X64ARM_LOCAL_SHARED_SEMAPHORE");return !value || std::string_view(value)!="0";}();
            const auto& shared=object.shared_event;
            if(shared && !local_shared_semaphore)return false;
            const auto increment=static_cast<std::uint32_t>(arg(1));
            trace_event_operation('L',arg(0),key,increment);
            // 診斷：X64ARM_TRACE_COORDINATED 時統計 ReleaseSemaphore 交回完整路徑的原因。
            static std::array<std::atomic<std::uint64_t>,4> release_refused{};
            const auto refuse_release=[&](unsigned reason){if(trace){const auto hits=release_refused[reason].fetch_add(1,std::memory_order_relaxed)+1;if(hits==1 || !(hits&0xffffU))std::fprintf(stderr,"[coordinated_release] reason=%u(0參數 1超過上限 2已登錄等待 3等待封包) hits=%llu handle=0x%llx increment=%u count=%u maximum=%u\n",reason,static_cast<unsigned long long>(hits),static_cast<unsigned long long>(arg(0)),increment,object.count,object.maximum);}return false;};
            if(std::bit_cast<std::int32_t>(increment)<=0)return refuse_release(0);
            if(shared?increment>shared->maximum()-shared->count():increment>object.maximum-object.count)return refuse_release(1);
            const auto previous=arg(2);
            if(previous){try{memory.check(GuestAddress{previous},4,Access::Write);}catch(...){return false;}}
            const auto same_object=detail::semaphore_waiter_matcher(runtime_.wait_objects,found->second,found->first);
            bool callbacks=false; // 登錄等待或執行緒池等待以此號誌為目標，加計數後就地派送。
            for(const auto& [id,wait]:registered_waits_){(void)id;if(same_object(wait.target)){callbacks=true;break;}}
            if(!callbacks)callbacks=threadpool_wait_targets(same_object);
            if(callbacks && !local_signal_callbacks())return refuse_release(2);
            for(const auto& [id,wait]:wait_completion_packets_){(void)id;if(wait.phase==WaitCompletionPacketState::Phase::Armed && same_object(wait.target))return refuse_release(3);}
            const bool waiters=x86_?has_waiters(same_object):waiting;
            if(shared){
                std::uint32_t before{};
                if(shared->release(increment,&before))return false;
                if(previous)memory.store(GuestAddress{previous},32,before);
                detail::debug_semaphore(waiters?"c-shared-release-resolve":"c-shared-release",arg(0),before,before+increment,key);
            }else{
                if(previous)memory.store(GuestAddress{previous},32,object.count);
                detail::debug_semaphore(waiters?"c-release-resolve":"c-release",arg(0),object.count,object.count+increment,key);
                object.count+=increment;
            }
            value=1;
            if(waiters)(void)resolve_thread_waits(memory,ThreadWakeScope::Objects);
            if(callbacks)dispatch_signaled_callbacks(memory);
            // 發出訊號（交出工作）的呼叫者短暫保住 vCPU，不在送出後立刻被搶占或重選擠下（見 resident_preempt_plan）。
            thread->second.wake_grant_ticks=detail::monotonic_ticks();
        }else if(wait_service){
            const bool multiple=symbol.find("Multiple")!=std::string_view::npos;
            const auto count=multiple?static_cast<std::uint32_t>(arg(0)):1U;
            std::uint32_t timeout=static_cast<std::uint32_t>(arg(multiple?3:1));
            const bool all=multiple && static_cast<std::uint32_t>(arg(2));
            bool alertable=symbol.ends_with("Ex") && static_cast<std::uint32_t>(arg(multiple?4:2));
            if(nt_wait){
                // NtWaitForSingleObject(handle, BOOLEAN alertable, timeout*)：只關心逾時是否為 0。
                const auto nonzero=nt_timeout_nonzero(arg(2));
                if(!nonzero)return false;
                timeout=*nonzero?1U:0U;alertable=static_cast<std::uint8_t>(arg(1))!=0;
            }
            if(!count || count>64)return refuse_wait(CoordinatedTrace::BadCount);
            // 直接進入的 NT 等待已有警示時警示優先（物件未就緒時下方回 STATUS_ALERTED），APC 留到下一次可警示等待。
            if(alertable && !thread->second.apcs.empty() && !(nt_wait && !alerted_threads_.empty() && alerted_threads_.contains(key)))
                return refuse_wait(CoordinatedTrace::PendingApc);
            std::vector<std::uint64_t> handles;handles.reserve(count);
            for(unsigned i=0;i<count;++i)handles.push_back(multiple?memory.load(GuestAddress{arg(1)+i*(x86_?4U:8U)},pointer_bits):arg(0));
            std::size_t first=handles.size(),available=0;
            // 共用命名空間物件須在共用鎖下判斷與消耗：單一 handle 時在這裡取鎖，與等待解析相同；鎖持有到消耗完成。多個 handle 的 WaitAll
            // 原子性與鎖選擇留給完整路徑。X64ARM_LOCAL_SHARED_WAIT=0 交回完整路徑。
            static const bool local_shared_wait=[] {const auto* value=std::getenv("X64ARM_LOCAL_SHARED_WAIT");return !value || std::string_view(value)!="0";}();
            std::optional<SharedEventLock> shared_lock;
            for(std::size_t i=0;i<handles.size();++i){
                if(std::find(handles.begin(),handles.begin()+static_cast<std::ptrdiff_t>(i),handles[i])!=handles.begin()+static_cast<std::ptrdiff_t>(i))return refuse_wait(CoordinatedTrace::DuplicateHandle);
                bool signaled=false;
                if(const auto object=runtime_.wait_objects.find(handles[i]);object!=runtime_.wait_objects.end()){
                    if(!(object->second.access&0x100000))return refuse_wait(CoordinatedTrace::NoAccess);
                    if(const auto descriptor_lock=runtime_.wait_lock_descriptor(object->second);descriptor_lock>=0){
                        if(!local_shared_wait || handles.size()>1)return refuse_wait(CoordinatedTrace::SharedObject);
                        // 共用 event／號誌以原子操作取用，不取整個 session 共用的命名空間鎖（其他程序可能持鎖數秒，協調者會跟著停住）。
                        if(!runtime_.lock_free_wait_object(object->second))shared_lock.emplace(descriptor_lock);
                    }
                    signaled=runtime_.wait_ready(object->second,handles,all,key);
                }else if(const auto target=thread_id(handles[i])){
                    if(!(thread_access(handles[i])&0x100000))return refuse_wait(CoordinatedTrace::NoAccess);
                    signaled=threads_.items.at(target).status==ThreadStatus::Exited;
                }else{
                    // 診斷：X64ARM_TRACE_COORDINATED 時列出常被拒絕的 handle 值與呼叫位址。
                    if(trace){static std::map<std::pair<std::uint64_t,std::uint64_t>,std::uint64_t> seen;const std::pair<std::uint64_t,std::uint64_t> where{handles[i],memory.load(GuestAddress{state.reg(Gpr::Rsp)},pointer_bits)};
                        if(const auto hits=++seen[where];hits==1 || !(hits&0xffffU))std::fprintf(stderr,"[coordinated_other_handle] handle=0x%llx return=0x%llx timeout=%u hits=%llu thread=%llu\n",static_cast<unsigned long long>(where.first),static_cast<unsigned long long>(where.second),timeout,static_cast<unsigned long long>(hits),static_cast<unsigned long long>(key));}
                    return refuse_wait(CoordinatedTrace::OtherHandle); // 子程序、檔案 I/O 與無效 handle 交回完整路徑。
                }
                if(signaled){++available;if(first==handles.size())first=i;}
            }
            // 共用 event／號誌的訊號可能在判斷後被其他等待者取走：取不到時與未就緒相同處理。
            const auto acquired=(all?available==handles.size():available!=0)?runtime_.acquire_wait_objects(handles,all,first,key):std::nullopt;
            if(acquired){
                value=all?0:first;
                if(*acquired!=SIZE_MAX)value=0x80U+(all?0:*acquired);
                for(std::size_t i=0;i<handles.size();++i)if(all || i==first){
                    const auto object=runtime_.wait_objects.find(handles[i]);
                    if(object!=runtime_.wait_objects.end() && object->second.kind==WaitObject::Kind::Semaphore)
                        detail::debug_semaphore("c-take",handles[i],runtime_.wait_state(object->second).count+1,runtime_.wait_state(object->second).count,key);
                    trace_event_operation('W',handles[i],key,memory.load(GuestAddress{state.reg(Gpr::Rsp)},pointer_bits));
                }
            }else if(!timeout){
                // 物件未就緒：與 Windows 的 TestForAlertPending 相同，可警示等待先清除 NtAlertThread 警示，之後才判斷零逾時（APC 已在上方交回完整路徑）。
                // NT 等待（直接進入的 NtWaitForSingleObject，或經 invoke_nt_native 轉成 kernel32 等待者）回 STATUS_ALERTED；Win32 等待的
                // kernel32 收到 STATUS_ALERTED 後以相同逾時重新等待，警示被消耗、結果仍是逾時（與完整路徑的 ThreadWait::native_alert 相同）。
                bool native_alert=nt_wait;
                if(!native_alert && alertable){
                    const auto& frames=key==threads_.current?runtime_.callbacks:thread->second.callbacks;
                    if(!frames.empty() && frames.back().continuation==Continuation::NativeOperation)
                        if(const auto op=native_operations_.find(frames.back().value);op!=native_operations_.end())
                            native_alert=op->second.symbol=="NtWaitForSingleObject" || op->second.symbol=="NtSignalAndWaitForSingleObject" || op->second.symbol.starts_with("NtWaitForMultipleObjects");
                }
                const bool alerted=alertable && !alerted_threads_.empty() && alerted_threads_.erase(key)!=0;
                value=alerted && native_alert?0x101U:258U;
            }
            else return refuse_wait(CoordinatedTrace::MustBlock);
        }else return false;
        if(nt_wait)thread->second.last_native_status=static_cast<std::uint32_t>(value);
        arg.return_to(state,value);
        ++state.tsc;state.rep_compare={};
        return true;
    }
    if(x86_)return false;
    const auto mapping=detail::resident_mapping_service(symbol);
    const bool extended=mapping==detail::ResidentMappingService::Process;
    const bool allocation2=mapping==detail::ResidentMappingService::Allocation2;
    // 直接 syscall 的 NtQueryVirtualMemory／NtReadVirtualMemory（目標為本程序）：invoke_process_memory 的 NT 分支同步完成、不經客體回呼，
    // 與 VirtualQueryEx／ReadProcessMemory 共用同一 provider 與錯誤對應。FH6 保護層每秒數十到上百次原本都結束平行批次。
    // 其他程序的 handle 交回完整路徑。X64ARM_LOCAL_NT_MEMORY=0 關閉。
    static const bool local_nt_memory=[] {const auto* value=std::getenv("X64ARM_LOCAL_NT_MEMORY");return !value || std::string_view(value)!="0";}();
    const bool nt_memory=local_nt_memory && descriptor.family=="ntdll.dll" &&
        (descriptor.symbol=="NtQueryVirtualMemory" || descriptor.symbol=="NtReadVirtualMemory") && current_process_handle(state.reg(Gpr::Rcx));
    if(!local_mapping || (!nt_memory && (descriptor.family!="kernel32.dll" || mapping==detail::ResidentMappingService::None)))return false;
    if(!nt_memory && (extended || allocation2) && !(allocation2 && !state.reg(Gpr::Rcx)) &&
       !current_process_handle(state.reg(Gpr::Rcx)))return false;
    // 先排空 worker 服務，再暫借身分；Restore 必須先於 mapping_guard 解構，
    // 避免等待取鎖或釋放鎖後的空窗讓 worker 把 TLS／FLS 寫進另一執行緒的狀態。
    const std::unique_lock mapping_guard(detail::parallel_mapping_mutex());
    const auto key=resident_context_key(state);const auto thread=threads_.items.find(key);
    if(thread==threads_.items.end() || thread->second.teb!=state.gs_base)return false;
    const auto previous=threads_.current;const auto saved_error=last_error_;
    const auto entry_error=static_cast<std::uint32_t>(memory.load(GuestAddress{state.gs_base+0x68},32));
    struct Restore {
        WindowsServices& self;std::uint64_t previous,current;std::uint32_t error;
        ~Restore(){self.threads_.current=previous;if(current!=previous)self.last_error_=error;}
    } restore{*this,previous,key,saved_error};
    threads_.current=key;last_error_=entry_error;
    entry_runtime_profile::Scope duration(entry_runtime_profile::Kind::Service,state.rip.value,symbol);
    refresh_guard_table(memory);
    const auto result=invoke_process_memory(state,memory,descriptor);
    if(result)throw std::logic_error("虛擬記憶體服務意外終止客體");
    if(last_error_!=entry_error)memory.store(GuestAddress{state.gs_base+0x68},32,last_error_);
    refresh_guard_table(memory);
    ++state.tsc;state.rep_compare={};
    return true;
}
#endif
#include "registry_service_dependencies.inc"
bool WindowsServices::registry_dependent_call(std::string_view family,std::string_view symbol) const {
    return registry_dependent_service({family,symbol,0});
}
// 目前執行緒等同程序的登錄交易發布後再從原 RIP 重新進入；尚未讀寫 API 輸出。
void WindowsServices::park_registry_io_call(GuestState& state,GuestMemory& memory){
    auto& thread=threads_.items.at(threads_.current);
    thread.registry_deferred_wait.emplace(std::move(thread.wait));
    // 延後當下就登記順位：交易的擁有者可能在排程器檢查等待者之前就開始下一筆。
    if(!std::exchange(thread.registry_turn,true))++registry_turns_;
    thread.registry_yielded=false;
    thread.status=ThreadStatus::Waiting;thread.wait={};
    thread.wait.kind=ThreadWaitKind::RegistryIo;
    // 入口尚未同步 TEB；客體 Get／SetLastError 常式可直接更新它。
    if(runtime_.image.base)last_error_=static_cast<std::uint32_t>(memory.load(
        GuestAddress{x86_?state.fs_base+0x34:state.gs_base+0x68},32));
    schedule(state,memory);
}
bool WindowsServices::defer_registry_io_call(GuestState& state,GuestMemory& memory,bool nested){
    // 服務內部的巢狀呼叫只能當場完成，不參與順位讓出。
    if((!registry_io_busy_ && (nested || !registry_turns_)) || runtime_.forced_exit_code())return false;
    // 續行尚未 pop callback frame，普通入口也尚未讀寫 API 輸出；等待後可安全重新進入。
    const auto dependent=[&]{
        const auto table=runtime_service_descriptors();
        if(state.rip.value>=stub_base_.value && (state.rip.value-stub_base_.value)%16==0){
            const auto index=(state.rip.value-stub_base_.value)/16;
            if(index<services.size())return registry_dependent_service({"kernel32.dll",services[index].name,services[index].arguments,services[index].wide_arguments});
            if(index-services.size()<table.size())return registry_dependent_service(table[index-services.size()]);
        }
        return true;
    };
    if(!registry_io_busy_){
        // 先前因交易延後的執行緒醒來後先開始一次：連續讀寫登錄的執行緒每次交易結束都立刻開始下一筆，
        // 其他執行緒醒來時門閂又被占用，會無限期輪不到。每次呼叫最多讓出一次，優先序較低的等待者不會反過來擋住目前執行緒。
        auto& current=threads_.items.at(threads_.current);
        if(!dependent())return false;
        if(std::exchange(current.registry_turn,false)){--registry_turns_;current.registry_yielded=false;return false;}
        if(std::exchange(current.registry_yielded,false))return false;
        std::size_t turns{};bool ready=false;
        for(const auto& [id,thread]:threads_.items){
            (void)id;if(!thread.registry_turn)continue;
            ++turns;ready=ready || (!thread.suspended && (thread.status==ThreadStatus::Runnable ||
                (thread.status==ThreadStatus::Waiting && thread.wait.kind==ThreadWaitKind::RegistryIo)));
        }
        registry_turns_=turns; // 已結束的執行緒不再占用順位。
        if(!ready)return false;
        current.registry_yielded=true;
        if(runtime_.image.base)last_error_=static_cast<std::uint32_t>(memory.load(
            GuestAddress{x86_?state.fs_base+0x34:state.gs_base+0x68},32));
        threads_.yield=true;schedule(state,memory);return true;
    }
    const auto transfer=[&]{
        // 入口尚未同步 TEB；客體 Get／SetLastError 常式可直接更新它。
        if(runtime_.image.base)last_error_=static_cast<std::uint32_t>(memory.load(
            GuestAddress{x86_?state.fs_base+0x34:state.gs_base+0x68},32));
        schedule(state,memory);
    };
    // 私有 I/O 完成後先退回保留的 C++ 交易框架。這是續行交接，並非讓
    // owner 以較高優先序執行一般客體；其他 API 尚未開始，原 RIP／參數可保留。
    // 若只等一般優先序輪替，巢狀單框架中的高優先序鎖競爭者可能永久壓住 owner。
    if(threads_.current!=registry_io_owner_ && registry_io_ready()){
        transfer();
        if(threads_.current!=registry_io_owner_)throw HostCallFault("已完成的登錄 I/O 沒有恢復原呼叫者");
    }
    // owner 的 C++ 交易框架仍在外層。控制待辦的派送可能早於 cooperative_stop，
    // 必須沿 SDK 的巢狀返回契約離開這次執行，讓原框架提交或回滾。
    // 只原地返回會讓 resident 派送器反覆重派同一 RIP，並不保證到達 stop 檢查。
    if(threads_.current==registry_io_owner_){
        if(!registry_io_ready())throw HostCallFault("登錄 I/O 原呼叫者在完成前被重新派送");
        ExecutionResult result;result.reason=StopReason::Returned;result.rip=state.rip;
        throw NestedExecutionStop(std::move(result));
    }
    if(!dependent())return false;
    park_registry_io_call(state,memory);return true;
}
namespace detail {
// windows_threads.cpp：vCPU 取樣器（X64ARM_TRACE_VCPU_SAMPLES）登錄協調者（宿主主執行緒，執行 slot 0）。
const char* vcpu_sample_path() noexcept;
void vcpu_sample_register_coordinator(const GraphicsMutex*) noexcept;
}
std::optional<std::uint32_t> WindowsServices::invoke(GuestState& state, GuestMemory& memory) {
    if(detail::vcpu_sample_path())detail::vcpu_sample_register_coordinator(&graphics_mutex());
    detail::peek_idle_invalidate(); // 完整服務路徑可能送出訊息或改 GUI 狀態
    if(detail::api_ring_enabled())detail::api_ring_record(state.reg(Gpr::Rsp),state.rip.value,state.reg(Gpr::Rcx),state.reg(Gpr::Rdx));
    return invoke_boundary(state,memory);
}
std::optional<std::uint32_t> WindowsServices::invoke_boundary(GuestState& state,GuestMemory& memory,
                                                            const ResidentHostEnvironment* environment) {
    const bool nested_entry=std::exchange(nested_service_entry_,false);
    // 協調者已接手此執行緒的完整 provider；成功、等待與例外均由同一流程完成。
    // worker 的窄服務不經這裡，也不能提早清掉尚未處理的協調請求。
    resident_service_requests_.erase(threads_.current);graphics_service_epilogue_=false;
    d3d11_stream_quiesced();d3d11_stream_rethrow();
    // 協調者自己的客體狀態（視窗程序、計時器等宿主啟動的回呼內執行的客體碼）不經 worker 的窄服務，每個服務都走下面的完整流程。
    // 程式把整個主迴圈放在訊息回呼裡時（Tales of Symphonia 每幀約 2.5 萬次 GetLastError／SetLastError／locale::id），這些只讀寫
    // TEB 或客體記憶體、不碰排程狀態的服務先試同一份 worker 實作；拒絕（回 false）沒有副作用，照舊往下走。
    // 協調者正持獨占映射鎖時不試（窄服務要取共用鎖）。X64ARM_BOUNDARY_NARROW=0 關閉。
    {
        static const bool narrow=[] {const auto* value=std::getenv("X64ARM_BOUNDARY_NARROW");return !value || std::string_view(value)!="0";}();
        if(narrow && trace_services_.empty() && !service_counts_enabled_ && !detail::parallel_mapping_mutex().writer_waiting()){
            const auto symbol=name(state.rip);
            if((symbol=="GetLastError" || symbol=="SetLastError" || symbol=="??Bid@locale@std@@QAEIXZ" || symbol=="??Bid@locale@std@@QEAA_KXZ") &&
               !detail::stub_method_shadows_system_api(stub_base_,state.rip)){
                ResidentServiceProgress progress=ResidentServiceProgress::Coordinator;
                if(invoke_parallel_service_impl(state,memory,progress))return std::nullopt;
            }
            // CRT 的 locale 鎖（狀態在宿主的 file_locks；客體狀態格啟用時由客體常式自己處理）：無人持有或自己重入的取得、
            // 以及沒有等待者的釋放只改擁有者與遞迴次數，與完整路徑寫入相同的狀態；要等待、釋放時有人在等或狀態不符照舊往下走。
            // Tales of Symphonia 每幀各約 3850 次。
            else if((symbol=="_lock_locales" || symbol=="_unlock_locales") && !guest_locale_lock_state_.value){
                const auto found=runtime_.file_locks.find(UINT64_MAX);
                bool done=false;
                if(symbol=="_lock_locales"){
                    if(found==runtime_.file_locks.end() || !found->second.owner || found->second.owner==threads_.current){
                        auto& lock=runtime_.file_locks[UINT64_MAX];
                        if(lock.recursion!=UINT32_MAX){lock.owner=threads_.current;++lock.recursion;done=true;}
                    }
                }else if(found!=runtime_.file_locks.end() && found->second.owner==threads_.current && found->second.recursion){
                    auto& lock=found->second;
                    const bool last=lock.recursion==1;
                    const bool waited=last && any_live_thread([](const auto& item){
                        return item.second.status==ThreadStatus::Waiting && item.second.wait.kind==ThreadWaitKind::CrtLock &&
                            !item.second.wait.handles.empty() && item.second.wait.handles[0]==UINT64_MAX;});
                    if(!waited){if(!--lock.recursion)lock.owner=0;done=true;}
                }
                if(done)try{
                    const auto sp=state.reg(Gpr::Rsp);
                    const auto target=memory.load(GuestAddress{sp},x86_?32:64);
                    state.rip=GuestAddress{target};state.reg(Gpr::Rsp)=x86_?static_cast<std::uint32_t>(sp+4):sp+8;
                    return std::nullopt;
                }catch(const MemoryFault&){
                    // 返回位址讀不到：復原鎖狀態，交給完整路徑依原契約處理。
                    auto& lock=runtime_.file_locks[UINT64_MAX];
                    if(symbol=="_lock_locales"){if(!--lock.recursion)lock.owner=0;}else{lock.owner=threads_.current;++lock.recursion;}
                }
            }
        }
    }
#ifdef X64ARM_HOST_SERVICES_MANAGED_FP
    if(registry_io_busy_ && environment){environment->restore();environment=nullptr;}
#endif
    if(defer_registry_io_call(state,memory,nested_entry))return std::nullopt;
    // 相依表判定可在交易期間執行的服務，內部仍可能以巢狀呼叫用到登錄或 handle：由這一層承接，還原後等交易發布再重做。
    // 只有交易進行中才走這裡，平常不多做任何事。
    if(registry_io_busy_ && !nested_entry && !runtime_.forced_exit_code()){
        const auto entry=state;const auto thread=threads_.current;const auto entry_error=last_error_;
        struct Scope {unsigned& count;explicit Scope(unsigned& value):count(value){++count;}~Scope(){--count;}};
        bool retry=false;std::optional<std::uint32_t> result;
        try{
            const Scope scope{registry_retry_scopes_};
            nested_service_entry_=true; // 重新進入同一入口，不再建立一層承接。
            result=invoke_boundary(state,memory);
        }catch(const RegistryIoDeferred&){retry=true;}
        if(!retry)return result;
        if(threads_.current!=thread || !registry_io_busy_)throw HostCallFault("登錄交易等待期間服務已切換執行緒，無法重做");
        const auto elapsed=state.tsc;state=entry;state.tsc=elapsed;last_error_=entry_error;
        park_registry_io_call(state,memory);return std::nullopt;
    }
    // 額外的主控台螢幕緩衝區：只在程式建立過螢幕緩衝區時檢查服務名稱與 handle（見 console_screen_enter）。
    struct ScreenScope {WindowsServices& self;bool active;~ScreenScope(){if(active)self.console_screen_leave();}}
        screen_scope{*this,console_screen_count_ && console_screen_enter(state,memory)};
    entry_runtime_profile::Scope duration(entry_runtime_profile::Kind::Service,state.rip.value,
        entry_runtime_profile::enabled()?name(state.rip):std::string_view{});
    static const bool trace_slow_calls=std::getenv("X64ARM_TRACE_SLOW_CALLS")!=nullptr;
    struct CountScope {
        WindowsServices& self;GuestMemory& memory;std::uint64_t rip,thread;bool trace;std::chrono::steady_clock::time_point start;
        const char* phase_name{"boundary"};std::chrono::steady_clock::time_point phase_start{start};
        void phase(const char* next){
            if(!trace)return;
            const auto now=std::chrono::steady_clock::now();
            const auto elapsed=std::chrono::duration_cast<std::chrono::microseconds>(now-phase_start).count();
            if(elapsed>=5000){const auto symbol=self.name(GuestAddress{rip});
                std::fprintf(stderr,"slow_service_phase pid=%llu thread=%llu phase=%s duration_us=%lld end_unix_us=%llu name=%.*s\n",
                    static_cast<unsigned long long>(self.process_id()),static_cast<unsigned long long>(thread),phase_name,
                    static_cast<long long>(elapsed),static_cast<unsigned long long>(startup_profile::unix_us()),static_cast<int>(symbol.size()),symbol.data());}
            phase_name=next;phase_start=now;
        }
        ~CountScope(){
            // 只回應 3 秒報告器的要求；不讀取客體自由串列、不停止 worker、不累積逐筆配置。
            if(take_guest_memory_sample_request()){
                const auto u=memory.usage();GuestMemoryUsage g;
                g.committed=u.committed;g.private_commit=u.private_commit;g.peak_committed=u.peak_committed;
                g.peak_private_commit=u.peak_private_commit;g.virtual_size=u.virtual_size;
                g.service_heap_blocks=self.allocations_.size();
                for(const auto& [address,size]:self.allocations_){(void)address;g.service_heap_bytes+=size;g.service_heap_largest=std::max(g.service_heap_largest,static_cast<std::uint64_t>(size));if(size>=1024U*1024U){g.large_heap_bytes+=size;++g.large_heap_blocks;}}
                g.quick_heap_blocks=self.heap_quick_blocks_.size();
                for(const auto& [address,block]:self.heap_quick_blocks_){(void)address;g.quick_heap_bytes+=block.size;}
                if(self.guest_heap_chunked_)for(const auto bits:self.guest_heap_chunk_bits_)g.small_heap_mapped+=static_cast<std::uint64_t>(std::popcount(bits))*detail::guest_heap_layout::guest_heap_chunk;
                else if(self.guest_heap_base_)g.small_heap_mapped=self.guest_heap_next_-self.guest_heap_base_;
                record_guest_memory_usage(g);
            }
            if(!self.service_counts_enabled_ && !trace)return;
            phase("finished");
            const auto now=std::chrono::steady_clock::now();
            const auto elapsed=std::chrono::duration_cast<std::chrono::microseconds>(now-start).count();
            if(trace && elapsed>=5000){const auto symbol=self.name(GuestAddress{rip});
                std::fprintf(stderr,"slow_service pid=%llu thread=%llu current=%llu rip=0x%llx duration_us=%lld end_unix_us=%llu name=%.*s\n",
                    static_cast<unsigned long long>(self.process_id()),static_cast<unsigned long long>(thread),static_cast<unsigned long long>(self.threads_.current),
                    static_cast<unsigned long long>(rip),static_cast<long long>(elapsed),static_cast<unsigned long long>(startup_profile::unix_us()),static_cast<int>(symbol.size()),symbol.data());}
            if(!self.service_counts_enabled_)return;auto& c=self.service_counts_[rip];++c.calls;
            c.ns+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now-start).count());
            if(!self.service_counts_directory_.empty() && (++self.service_count_events_&1023)==0 && now-self.service_count_dumped_>std::chrono::seconds(5))self.dump_service_counts();}
    } count_scope{*this,memory,state.rip.value,threads_.current,trace_slow_calls,(service_counts_enabled_ || trace_slow_calls)?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{}};
#ifdef X64ARM_HOST_SERVICES_MANAGED_FP
    // 非數學服務仍沿用宿主環境；同一入口也支援動態資格撤銷後的完整流程。
    if(environment && runtime_compute_boundary(state.rip)!=3
#ifdef X64ARM_HOST_SERVICES_RETAINED_FP
       && runtime_compute_boundary(state.rip)!=7
#endif
       ){environment->restore();environment=nullptr;}
#endif
    // 服務可能撤銷可執行映射或移除執行權限；客體恢復執行前先讓 CFG 快速路徑的已驗證目標失效。
    // 進入時也先核對，讓本次服務（例如 CFG 完整檢查）填入的目標不被先前的變更一併清掉。
    refresh_guard_table(memory);
    struct Refresh { WindowsServices& self;GuestMemory& memory;~Refresh(){self.refresh_guard_table(memory);} } refresh{*this,memory};
    // CFG 是控制流程邊界，不是 OS 呼叫：沿用完整目標檢查，但不更新
    // LastError、權杖、GUI 資源或 IO。時間與喚醒仍由指令退休流程處理。
    // 啟用 API trace 或待處理 job 結束時，保留原有完整入口行為。
    poll_machine_shutdown();
    if(trace_services_.empty() && !runtime_.forced_exit_code() &&
       (state.rip.value==callback_return_.value+0x60 || state.rip.value==callback_return_.value+0x70)){
        startup_profile::Scope measurement("api",startup_profile::enabled()?name(state.rip):std::string_view{});
        return invoke_service(state,memory);
    }
    // 純量 CRT 與記憶體操作是計算邊界；時間、排程與 IO 輪詢仍由 after_instructions／wake_threads 處理。
    // 此類操作不改 LastError、權杖或 GUI 資源，無需每次執行完整 OS 入口前後處理。
    const auto runtime_begin=stub_base_.value+services.size()*16;
    const auto runtime_table=runtime_service_descriptors();
    const auto* runtime_descriptor=state.rip.value>=runtime_begin && state.rip.value-runtime_begin<runtime_table.size()*16 &&
        (state.rip.value-runtime_begin)%16==0?&runtime_table[(state.rip.value-runtime_begin)/16]:nullptr;
    const auto boundary=runtime_compute_boundary(state.rip);
    const bool memory_operation=boundary==1,string_operation=boundary==2;
    if(runtime_descriptor && (boundary==12 || boundary==13 || boundary==15 || (boundary==14 && runtime_.pointer_cookie)) && trace_services_.empty() && !startup_profile::enabled() &&
       !runtime_.forced_exit_code() && !threads_.yield && runtime_.heap_locks.empty() && exceptions_.stack.empty()){
        // 純狀態／日期家族使用常駐 ARM64 服務入口；ABI、輸出範圍、LastError 與故障沿用同一 provider。
        // 日期及 locale 轉換經 SDK 的宿主 FP 保存邊界，Win32 仍保留 x87 與 stdcall 契約。
        const auto error_address=x86_?state.fs_base+0x34:state.gs_base+0x68;
        if(runtime_.image.base)last_error_=static_cast<std::uint32_t>(memory.load(GuestAddress{error_address},32));
        const auto entry_error=last_error_;const auto result=invoke_runtime(state,memory,*runtime_descriptor);
        if(runtime_.image.base && last_error_!=entry_error)memory.store(GuestAddress{error_address},32,last_error_);
        return result;
    }
    if(runtime_descriptor && trace_services_.empty() && !startup_profile::enabled() && !runtime_.forced_exit_code() &&
       graphics_context_service((state.rip.value-runtime_begin)/16) && !dxgi_guest_layers()){
        // 與完整入口相同同步 TEB LastError（含 x86）；裝置鎖等待等排程由 provider 更新 concurrency epoch，
        // 核心常駐邊界據此交回宿主。HeapLock 等待沿用 invoke_service 的同一檢查。
        const auto thread=threads_.current;
        if(runtime_.image.base)last_error_=static_cast<std::uint32_t>(memory.load(GuestAddress{x86_?state.fs_base+0x34:state.gs_base+0x68},32));
        const auto entry_error=last_error_;
        std::optional<std::uint32_t> result;
        if(!await_heap_service(state,memory,*runtime_descriptor))result=invoke_runtime(state,memory,*runtime_descriptor);
        if(runtime_.image.base && (last_error_!=entry_error || threads_.current!=thread))
            memory.store(GuestAddress{x86_?state.fs_base+0x34:state.gs_base+0x68},32,last_error_);
        // 只在常駐執行器內的服務後略過收尾；宿主迴圈路徑不會緊接 after_resident_parallel，留下旗標會讓之後的
        // 平行重新排程誤略過收尾。
        graphics_service_epilogue_=threads_.current==thread && resident_execution_depth_!=0;
        return result;
    }
    if(boundary==8 && x86_heap_compute_boundary(state.rip)){
        // 仍由同一 provider 執行 stdcall 參數、返回、配置、釋放及錯誤處理。
        // HeapLock／SEH 不在此資格內；服務不切換執行緒，TSC 只由核心退休一次。
        // 新增／撤銷映射及可執行頁寫入由 resident 服務的世代／MMU 邊界立即退出處理。
        // 時間與 I/O 輪詢沿用有界 after_instructions／wake_threads。
        if(runtime_.image.base)last_error_=static_cast<std::uint32_t>(memory.load(GuestAddress{state.fs_base+0x34},32));
        const auto result=invoke_service(state,memory);
        if(runtime_.image.base)memory.store(GuestAddress{state.fs_base+0x34},32,last_error_);
        return result;
    }
    // Win32 只共用整數計時查詢。可能切換執行緒、處理例外或涉及堆積鎖時保留完整入口。
    const bool x86_time=x86_ && boundary==9 && initialized_ && !threads_.yield && runtime_.heap_locks.empty() && exceptions_.stack.empty();
    if((!x86_ || x86_time) && trace_services_.empty() && !startup_profile::enabled() && !runtime_.forced_exit_code() &&
       runtime_descriptor){
        const auto& descriptor=*runtime_descriptor;
        // 類別 3 已由 runtime_compute_boundary 判定；不再每次呼叫以 descriptor 位址查表。
        if(boundary==3 && scalar_math_requested())if(const auto* operation=scalar_math_operation(descriptor)){
            invoke_scalar_math(state,memory,descriptor,*operation,runtime_.errno_cell,false,environment);return std::nullopt;
        }
        static const bool memory_boundary=[] {const auto* setting=std::getenv("X64ARM_CRT_MEMORY");return !setting || std::string_view(setting)!="0";}();
        // 沿用同一 provider 的範圍檢查、COW、別名、故障與可執行頁失效流程。
        static const bool string_boundary=[] {const auto* setting=std::getenv("X64ARM_CRT_STRINGS");return !setting || std::string_view(setting)!="0";}();
        // 字串與 errno 位址查詢沒有 OS／I/O 副作用；仍使用原有 ABI、範圍檢查及 COW。
        // 寫入 TEB 的合法客體操作須同步內部 LastError，不能由完整入口覆寫回舊值。
        if((memory_boundary && memory_operation) || (string_boundary && string_operation) ||
           (boundary==7 && crt_character_requested())){
            const auto result=boundary==7?invoke_crt_character(state,memory,descriptor,environment):
                                          invoke_runtime(state,memory,descriptor);
            if(runtime_.image.base)last_error_=static_cast<std::uint32_t>(memory.load(GuestAddress{state.gs_base+0x68},32));
            return result;
        }
        static const bool thread_boundary=[] {const auto* setting=std::getenv("X64ARM_THREAD_BOUNDARY");return !setting || std::string_view(setting)!="0";}();
        static const bool identity_boundary=[] {const auto* setting=std::getenv("X64ARM_IDENTITY_BOUNDARY");return !setting || std::string_view(setting)!="0";}();
        static const bool allocation_boundary=[] {const auto* setting=std::getenv("X64ARM_ALLOCATION_BOUNDARY");return !setting || std::string_view(setting)!="0";}();
        if((thread_boundary && boundary==4) || (identity_boundary && boundary==5) || (allocation_boundary && boundary==6) || boundary==8 || boundary==9 || boundary==10 || boundary==11){
            if(boundary==9 || boundary==11){prepare_machine_clock();if(runtime_.host_clock)retired(memory,0);}
            // 與完整入口相同：另一執行緒持有 HeapLock 時，共用 process heap 的 CRT 配置先等待。
            if(boundary==6 && await_heap_service(state,memory,descriptor))return std::nullopt;
            // TLS／SRW、身分查詢與 CRT 配置只操作程序內的狀態。
            // 身分仍由既有 provider 依目前排程 context 取得，不快取前一執行緒的結果。
            // 配置沿用同一 provider 的 errno、new-handler、invalid-parameter callback
            // 與精確故障；native MMU／程式碼映射變更會由核心常駐邊界交回宿主處理。
            // 共用 provider 保留 TEB LastError、鎖所有權、等待及精確故障；排程變更會更新
            // concurrency epoch，讓核心的常駐服務邊界立即交回宿主重新驗證。
            const auto error_address=x86_?state.fs_base+0x34:state.gs_base+0x68;
            if(runtime_.image.base)last_error_=static_cast<std::uint32_t>(memory.load(GuestAddress{error_address},32));
            const auto entry_error=last_error_;
            const auto tsc=state.tsc,nested=nested_instruction_count();
            struct PreserveThreadClock {
                GuestState& state;HostServices& services;std::uint64_t tsc,nested;
                ~PreserveThreadClock(){state.tsc=tsc+services.nested_instruction_count()-nested;}
            } clock{state,*this,tsc,nested};
            const auto result=invoke_runtime(state,memory,descriptor);
            // TEB 值仍等於進入時讀到的值才略過寫回（寫回含 COW 檢查，占此路徑宿主時間約兩成）。
            if(runtime_.image.base && last_error_!=entry_error)memory.store(GuestAddress{error_address},32,last_error_);
            return result;
        }
    }
#ifdef X64ARM_HOST_SERVICES_MANAGED_FP
    // 追蹤、關機或其他資格在進入後改變時，完整 provider 必須看到原宿主環境。
    if(environment)environment->restore();
#endif
    // CRT 排序／搜尋的比較器返回只推進計算狀態，不是新的 OS 呼叫。
    // 仍同步 TEB LastError 與退休時間；I/O、排程及關機由原有退休流程處理。
    // 有 GUI／Shell 邊界、Win32 SEH、追蹤或強制結束時保留完整入口。
    if(!x86_ && trace_services_.empty() && !startup_profile::enabled() && !runtime_.forced_exit_code() &&
       state.rip==callback_return_ && reusable_sort_callback()) {
            if(runtime_.image.base)last_error_=static_cast<std::uint32_t>(memory.load(GuestAddress{state.gs_base+0x68},32));
            const auto tsc=state.tsc, nested=nested_instruction_count();
            struct PreserveCallbackClock {
                GuestState& state;HostServices& services;std::uint64_t tsc,nested;
                ~PreserveCallbackClock(){state.tsc=tsc+services.nested_instruction_count()-nested;}
            } clock{state,*this,tsc,nested};
            const auto result=resume_callback(state,memory);
            if(runtime_.image.base)memory.store(GuestAddress{state.gs_base+0x68},32,last_error_);
            return result;
    }
    startup_profile::Scope measurement("api",startup_profile::enabled()?name(state.rip):std::string_view{});
    count_scope.phase("preamble");
    process_io::Scope io_scope(runtime_.io_counters,io_publisher_.get());
    struct GuiResources {
        GuiState& gui;
        explicit GuiResources(GuiState& value):gui(value) {
            startup_profile::Scope timer("api_preamble","gui_resources");gui.observe_resources();
        }
        ~GuiResources() {
            startup_profile::Scope timer("api_preamble","gui_resources");gui.observe_resources();
        }
    };
    std::optional<GuiResources> resource_scope;
    {
        startup_profile::Scope preamble("api_preamble","entry");
        poll_http_io();
        if(const auto code=runtime_.forced_exit_code()){record_job_exit(*code);return *code;}
        refresh_file_security_context();
        prune_x86_exception_callbacks(state,memory);
        resource_scope.emplace(gui_);
        notify_concurrency_changed();
        prepare_machine_clock();
        prepare_machine_shutdown();
        poll_machine_shutdown();
        if(const auto code=runtime_.forced_exit_code()){record_job_exit(*code);return *code;}
        if(runtime_.host_clock)retired(memory,0);
        if(runtime_.image.base)last_error_=static_cast<std::uint32_t>(memory.load(GuestAddress{x86_?state.fs_base+0x34:state.gs_base+0x68},32));
    }
    struct PreserveClock {
        GuestState& state;HostServices& services;std::uint64_t tsc,nested;
        ~PreserveClock(){state.tsc=tsc+services.nested_instruction_count()-nested;}
    } clock{state,*this,state.tsc,nested_instruction_count()};
    // X64ARM_TRACE_CALLS=<名稱,…>：輸出與 X64ARM_TRACE_SERVICES 相同，但不關閉常駐快速路徑與 worker 本地服務
    //（只看得到進入宿主慢路徑的呼叫）；用於啟動時序敏感、不能整體變慢的程式。名單以逗號分隔、比對完整名稱
    //（X64ARM_TRACE_SERVICES 是子字串比對，WinHttpCloseHandle 會連 CloseHandle 一起印出）。
    static const std::string light_trace=[]{const auto* value=std::getenv("X64ARM_TRACE_CALLS");return std::string(value?value:"");}();
    const std::string_view trace=trace_services_.empty()?std::string_view(light_trace):std::string_view(trace_services_);
    count_scope.phase("trace");
    const auto service_name=trace.empty()?std::string_view{}:name(state.rip);
    const auto listed=[&]{
        for(std::size_t at=0;at<=trace.size();){const auto end=std::min(trace.find(',',at),trace.size());if(trace.substr(at,end-at)==service_name)return true;at=end+1;}
        return false;
    };
    const bool tracing=!trace.empty() && (trace=="*" || (trace_services_.empty()?listed():trace.find(service_name)!=trace.npos));
    std::uint64_t trace_duplicate_output{};
    if(tracing && service_name=="DuplicateHandle")try{trace_duplicate_output=WindowsCall(state,memory,7)(3);}catch(const MemoryFault&){}
    if(tracing)std::fprintf(stderr,"[api] %.*s rcx=%llx rdx=%llx r8=%llx r9=%llx rsp=%llx\n",static_cast<int>(service_name.size()),service_name.data(),static_cast<unsigned long long>(state.reg(Gpr::Rcx)),static_cast<unsigned long long>(state.reg(Gpr::Rdx)),static_cast<unsigned long long>(state.reg(Gpr::R8)),static_cast<unsigned long long>(state.reg(Gpr::R9)),static_cast<unsigned long long>(state.reg(Gpr::Rsp)));
    if(tracing) {try {std::fprintf(stderr,"[api] return=%llx\n",static_cast<unsigned long long>(memory.load(GuestAddress{state.reg(Gpr::Rsp)},x86_?32:64)));}catch(const MemoryFault&) {}}
    if(tracing){
        std::fprintf(stderr,"[api] pid=%llu thread=%llu ticks=%llu\n",static_cast<unsigned long long>(process_id()),static_cast<unsigned long long>(threads_.current),static_cast<unsigned long long>(runtime_.clock_ticks));
        // X64ARM_TRACE_SERVICE_PEEK：追蹤到的呼叫當下讀出指定客體記憶體／暫存器（格式見 windows_trace_peek.hpp）。
        if(const char* peek=std::getenv("X64ARM_TRACE_SERVICE_PEEK"))detail::trace_memory_peek("api",state,memory,peek);
        // 可選的 frame pointer 鏈僅供診斷；省略 frame pointer 的客體不冒稱完整堆疊。
        if(std::getenv("X64ARM_TRACE_SERVICE_FRAMES")){
            auto frame=state.reg(Gpr::Rbp);const auto width=x86_?4U:8U;
            for(unsigned depth=0;depth<24 && frame>=state.reg(Gpr::Rsp) && frame-state.reg(Gpr::Rsp)<16*1024*1024;++depth){
                try{
                    const auto next=memory.load(GuestAddress{frame},static_cast<std::uint8_t>(width*8));
                    const auto address=memory.load(GuestAddress{frame+width},static_cast<std::uint8_t>(width*8));
                    std::fprintf(stderr,"[api] frame%u fp=%llx return=%llx\n",depth,static_cast<unsigned long long>(frame),static_cast<unsigned long long>(address));
                    if(next<=frame)break;frame=next;
                }catch(const MemoryFault&){break;}
            }
        }
        // 沿用例外處理及 CaptureStackBackTrace 的 AMD64 unwind；只在明確診斷時讀取。
        if(!x86_ && std::getenv("X64ARM_TRACE_SERVICE_UNWIND")){
            try {
                auto walk=state;
                const auto low=memory.load(GuestAddress{state.gs_base+16},64);
                const auto high=memory.load(GuestAddress{state.gs_base+8},64);
                walk.rip=GuestAddress{memory.load(GuestAddress{walk.reg(Gpr::Rsp)},64)};
                walk.reg(Gpr::Rsp)+=8;
                for(unsigned depth=0;depth<24 && walk.rip.value;++depth){
                    const auto sp=walk.reg(Gpr::Rsp);
                    if(sp<low || sp>=high || handles(walk.rip))break;
                    const auto* image=module_image(walk.rip.value,true);if(!image)break;
                    memory.check(walk.rip,1,Access::Execute);
                    std::fprintf(stderr,"[api] unwind%u pc=%llx sp=%llx\n",depth,
                        static_cast<unsigned long long>(walk.rip.value),static_cast<unsigned long long>(sp));
                    walk=virtual_unwind(memory,*image,walk.rip.value,walk,0).caller;
                    if(walk.reg(Gpr::Rsp)<=sp)break;
                }
            }catch(const MemoryFault&){}catch(const HostCallFault&){}
        }
        // 診斷（X64ARM_TRACE_SERVICE_STACK_TEXT=<位元組>）：列出呼叫者堆疊上方連續 8 字元以上的可列印 ASCII，
        // 用來讀出錯誤處理路徑在堆疊上組好的訊息；只讀取。
        static const unsigned stack_text=[] {const auto* value=std::getenv("X64ARM_TRACE_SERVICE_STACK_TEXT");if(!value || !*value)return 0U;
            unsigned bytes{};const std::string_view text{value};const auto parsed=std::from_chars(text.data(),text.data()+text.size(),bytes);
            return parsed.ec==std::errc{} && bytes<=65536?bytes:0U;}();
        if(stack_text){
            std::vector<std::uint8_t> bytes(stack_text);std::size_t readable=0;
            for(std::size_t offset=0;offset<bytes.size();offset+=256){
                std::array<std::uint8_t,256> chunk{};
                try{memory.read(GuestAddress{state.reg(Gpr::Rsp)+offset},chunk);}catch(const MemoryFault&){break;}
                std::copy_n(chunk.begin(),std::min<std::size_t>(256,bytes.size()-offset),bytes.begin()+static_cast<std::ptrdiff_t>(offset));readable=offset+256;
            }
            readable=std::min(readable,bytes.size());
            for(std::size_t i=0;i<readable;){
                std::size_t j=i;while(j<readable && bytes[j]>=0x20 && bytes[j]<0x7f)++j;
                if(j-i>=8)std::fprintf(stderr,"[api] stack_text +0x%zx %.*s\n",i,static_cast<int>(j-i),reinterpret_cast<const char*>(bytes.data()+i));
                i=j+1;
            }
        }
        // 診斷指定位置的客體狀態；僅讀取，不更動記憶體或 API 結果。
        static const auto observed_address=[]()->std::optional<std::uint64_t> {
            const auto* setting=std::getenv("X64ARM_TRACE_MEMORY_ADDRESS");if(!setting || !*setting)return std::nullopt;
            std::string_view value{setting};if(value.starts_with("0x") || value.starts_with("0X"))value.remove_prefix(2);
            std::uint64_t address{};const auto parsed=std::from_chars(value.data(),value.data()+value.size(),address,16);
            if(parsed.ec!=std::errc{} || parsed.ptr!=value.data()+value.size())return std::nullopt;
            return address;
        }();
        static const auto observed_size=[] {
            const auto* setting=std::getenv("X64ARM_TRACE_MEMORY_SIZE");if(!setting || !*setting)return 0U;
            const std::string_view text{setting};unsigned value{};
            const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
            return parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() && value<=4096?value:0U;
        }();
        if(observed_address)try {
            const auto value=memory.load(GuestAddress{*observed_address},64);
            std::fprintf(stderr,"[api] observe address=%llx value=%llx rbx=%llx rbp=%llx rsi=%llx rdi=%llx\n",static_cast<unsigned long long>(*observed_address),static_cast<unsigned long long>(value),static_cast<unsigned long long>(state.reg(Gpr::Rbx)),static_cast<unsigned long long>(state.reg(Gpr::Rbp)),static_cast<unsigned long long>(state.reg(Gpr::Rsi)),static_cast<unsigned long long>(state.reg(Gpr::Rdi)));
            if(observed_size){
                std::vector<std::uint8_t> bytes(observed_size);memory.read(GuestAddress{*observed_address},bytes);
                constexpr char digits[]="0123456789abcdef";std::string hex;hex.reserve(bytes.size()*2);
                for(const auto byte:bytes){hex.push_back(digits[byte>>4]);hex.push_back(digits[byte&15]);}
                std::fprintf(stderr,"[api] observe_bytes address=%llx size=%zu hex=%s\n",static_cast<unsigned long long>(*observed_address),bytes.size(),hex.c_str());
            }
        }catch(const MemoryFault&){}catch(const std::bad_alloc&){}
        try {
            const WindowsCall args(state,memory,6);
            const auto trace_text=[&](const char* label,std::uint64_t pointer,bool wide) {
                if(pointer){const auto value=wide?utf16_to_utf8(read_utf16(memory,GuestAddress{pointer})):ansi_to_utf8(read_ansi(memory,pointer));std::fprintf(stderr,"[api] %s=%s\n",label,value.c_str());}
            };
            if(service_name=="GetProcAddress") {
                if(args(1)>0xffff)trace_text("symbol",args(1),false);
                else std::fprintf(stderr,"[api] ordinal=%llu\n",static_cast<unsigned long long>(args(1)));
            }else if(service_name=="CoCreateInstance" || service_name=="CoGetClassObject" || service_name=="CoCreateInstanceEx"){
                // COM 啟用的 CLSID／IID（診斷用，只讀取；CoCreateInstance 的 IID 是第 4 個參數、CoGetClassObject 是第 4 個）。
                const auto guid=[&](std::uint64_t pointer){
                    if(!pointer)return std::string("null");std::array<std::uint8_t,16> g{};memory.read(GuestAddress{pointer},g);char text[40];
                    std::snprintf(text,sizeof(text),"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",g[3],g[2],g[1],g[0],g[5],g[4],g[7],g[6],g[8],g[9],g[10],g[11],g[12],g[13],g[14],g[15]);return std::string(text);};
                std::fprintf(stderr,"[api] clsid=%s iid=%s\n",guid(args(0)).c_str(),service_name=="CoCreateInstanceEx"?"-":guid(args(3)).c_str());
            }else if(std::getenv("X64ARM_TRACE_SERVICE_STRINGS") && (service_name=="wcscmp" || service_name=="_wcsicmp" || service_name=="wcsncmp" || service_name=="_wcsnicmp" ||
                     service_name=="strcmp" || service_name=="_stricmp" || service_name=="strncmp" || service_name=="_strnicmp" || service_name=="wcsstr" || service_name=="strstr")){
                // 比較類 CRT 函式的兩個字串（診斷用，只讀取）。
                const bool wide=service_name.find("wcs")!=service_name.npos;
                trace_text("left",args(0),wide);trace_text("right",args(1),wide);
            }else if(service_name=="strlen" && std::getenv("X64ARM_TRACE_SERVICE_STRINGS")){
                std::string value;
                for(unsigned n=0;n<256 && args(0);++n){const auto byte=memory.load(GuestAddress{args(0)+n},8);if(!byte)break;if(byte<32 || byte>126){value.clear();break;}value.push_back(static_cast<char>(byte));}
                if(!value.empty())std::fprintf(stderr,"[api] string=%s\n",value.c_str());
            }else if(service_name.starts_with("LoadLibrary"))trace_text("library",args(0),service_name.ends_with('W'));
            else if(service_name=="fopen" || service_name=="_wfopen" || service_name=="_fsopen" || service_name=="_wfsopen" ||
                    service_name=="freopen" || service_name=="_wfreopen" || service_name=="_open" || service_name=="_wopen" ||
                    service_name=="_sopen" || service_name=="_wsopen")trace_text("path",args(0),service_name.starts_with("_w"));
            else if(service_name=="fopen_s" || service_name=="_wfopen_s" || service_name=="freopen_s" || service_name=="_wfreopen_s" ||
                    service_name=="_sopen_s" || service_name=="_wsopen_s")trace_text("path",args(1),service_name.starts_with("_w"));
            else if(service_name.starts_with("CreateFileMapping"))trace_text("mapping",args(5),service_name.ends_with('W'));
            else if(service_name.starts_with("OpenFileMapping"))trace_text("mapping",args(2),service_name.ends_with('W'));
            else if(service_name.starts_with("OpenEvent") || service_name.starts_with("OpenMutex") || service_name.starts_with("OpenSemaphore"))
                trace_text("object",args(2),service_name.ends_with('W'));
            else if(service_name=="CreateProcessW" || service_name=="CreateProcessA")trace_text("command",args(1),service_name.ends_with('W'));
            else if(service_name=="getaddrinfo" || service_name=="GetAddrInfoW" || service_name=="GetAddrInfoExW" || service_name=="GetAddrInfoExA"){
                trace_text("host",args(0),service_name.ends_with('W'));trace_text("service",args(1),service_name.ends_with('W'));}
            else if(service_name.starts_with("RegOpenKey") || service_name.starts_with("RegCreateKey"))trace_text("registry_key",args(1),service_name.ends_with('W'));
            else if(service_name.starts_with("RegQueryValue") || service_name.starts_with("RegSetValue"))trace_text("registry_value",args(1),service_name.ends_with('W'));
            else if(service_name.starts_with("OpenService") || service_name.starts_with("CreateService"))trace_text("service_name",args(1),service_name.ends_with('W'));
            else if(service_name=="RoGetActivationFactory" || service_name=="RoActivateInstance"){
                const auto value=utf16_to_utf8(winrt_string_content(memory,args(0)));std::fprintf(stderr,"[api] runtime_class=%s\n",value.c_str());
                if(service_name=="RoGetActivationFactory" && args(1)){std::array<std::uint8_t,16> iid{};memory.read(GuestAddress{args(1)},iid);std::fprintf(stderr,"[api] activation_iid=");for(const auto byte:iid)std::fprintf(stderr,"%02x",static_cast<unsigned>(byte));std::fprintf(stderr,"\n");}
            }
            else if(service_name=="GdiInterop.CreateFontFromLOGFONT")trace_text("logfont_face",args(1)+28,true);
            else if(service_name=="Factory.CreateTextFormat")trace_text("font_family",args(1),true);
            else if(service_name=="CreateFontA" || service_name=="CreateFontW"){
                const WindowsCall font_args(state,memory,14);trace_text("font_face",font_args(13),service_name.ends_with('W'));
                std::fprintf(stderr,"[api] font height=%d width=%d weight=%u charset=%u\n",static_cast<std::int32_t>(font_args(0)),static_cast<std::int32_t>(font_args(1)),static_cast<unsigned>(font_args(4)),static_cast<unsigned>(font_args(8)));
            }
            else if(service_name.starts_with("EnumFontFamiliesEx") || service_name.starts_with("CreateFontIndirect")){
                const auto pointer=args(service_name.starts_with("EnumFont")?1:0);
                trace_text("logfont_face",pointer+28,service_name.ends_with('W'));
                std::fprintf(stderr,"[api] logfont charset=%u pitch_family=%u flags=%x\n",static_cast<unsigned>(memory.load(GuestAddress{pointer+23},8)),static_cast<unsigned>(memory.load(GuestAddress{pointer+27},8)),service_name.starts_with("EnumFont")?static_cast<unsigned>(args(4)):0U);
            }
        }catch(const MemoryFault&){}catch(const std::invalid_argument&){}catch(const HostCallFault&){}
        if(service_name.starts_with("CreateMutex") || service_name.starts_with("CreateEvent") || service_name.starts_with("CreateSemaphore") || service_name.starts_with("CreateWaitableTimer")){
            try {
                const WindowsCall args(state,memory,6);const auto sa=args(0);
                if(sa){
                    const auto descriptor=memory.load(GuestAddress{sa+(x86_?4:8)},x86_?32:64);
                    if(descriptor){
                        const auto sd=security::read_descriptor(memory,descriptor,x86_,true);
                        std::fprintf(stderr,"[api] security control=%x owner_bytes=%zu group_bytes=%zu\n",sd.control,sd.data[0].size(),sd.data[1].size());
                        for(unsigned part:{2U,3U})if(!sd.data[part].empty()){
                            std::fprintf(stderr,"[api] %s=",part==2?"sacl":"dacl");
                            for(const auto byte:sd.data[part])std::fprintf(stderr,"%02x",byte);
                            std::fprintf(stderr,"\n");
                        }
                    }
                }
            }catch(const MemoryFault&){}catch(const SecurityDescriptorError&){}
        }
        if(service_name=="CreateFileA" || service_name=="CreateFileW" || service_name.starts_with("GetFileAttributes") || service_name.starts_with("DeleteFile") || service_name.starts_with("CreateDirectory") || service_name.starts_with("GetFullPathName") || service_name.starts_with("SetCurrentDirectory")){
            try{const auto pointer=x86_?memory.load(GuestAddress{state.reg(Gpr::Rsp)+4},32):state.reg(Gpr::Rcx);const auto path=service_name.ends_with('W')?utf16_to_utf8(read_utf16(memory,GuestAddress{pointer})):ansi_to_utf8(read_ansi(memory,pointer));std::fprintf(stderr,"[api] path=%s\n",path.c_str());}catch(const MemoryFault&){}catch(const std::invalid_argument&){}
        }
    }
    if(tracing && state.rip.value>=stub_base_.value && state.rip.value<stub_base_.value+(services.size()+runtime_service_descriptors().size())*16) {
        const auto index=(state.rip.value-stub_base_.value)/16;const auto arguments=index<services.size()?services[index].arguments:runtime_service_descriptors()[index-services.size()].arguments;
        const auto wide=index<services.size()?services[index].wide_arguments:runtime_service_descriptors()[index-services.size()].wide_arguments;
        const auto aggregate=index<services.size()?0U:runtime_service_descriptors()[index-services.size()].aggregate_arguments;
        for(unsigned i=x86_?0:4;i<arguments;++i) {try {std::fprintf(stderr,"[api] arg%u=%llx\n",i,static_cast<unsigned long long>(WindowsCall(state,memory,arguments,true,wide,aggregate)(i)));}catch(const MemoryFault&) {break;}}
    }
    count_scope.phase("body");
    std::optional<std::uint32_t> result;
    direct_file_io_=false;
    if(state.rip.value>=stub_base_.value && state.rip.value<stub_base_.value+services.size()*16){
        const auto symbol=services[(state.rip.value-stub_base_.value)/16].name;direct_file_io_=symbol=="ReadFile" || symbol=="WriteFile";
    }
    try{result=invoke_service(state,memory);}
    catch(const service_callback::Suspended&){/* 客體回呼接續原 API；本次只發布已準備的狀態。 */}
    count_scope.phase("completion");
    if(!result && !gui_.clipboard_notifications.empty())dispatch_clipboard_notifications(state,memory);
    // 記憶體操作可合法寫入 TEB 本身；完整入口也不得用呼叫前的快照蓋回輸出。
    if((memory_operation || string_operation) && runtime_.image.base)last_error_=static_cast<std::uint32_t>(memory.load(GuestAddress{x86_?state.fs_base+0x34:state.gs_base+0x68},32));
    if(tracing)std::fprintf(stderr,"[api] %.*s rax=%llx last_error=%u errno=%llu\n",static_cast<int>(service_name.size()),service_name.data(),static_cast<unsigned long long>(state.reg(Gpr::Rax)),last_error_,static_cast<unsigned long long>(memory.load(GuestAddress{runtime_.errno_cell},32)));
    if(trace_duplicate_output && state.reg(Gpr::Rax))try{std::fprintf(stderr,"[api_duplicate_output] pid=%u thread=%llu handle=%llx\n",process_id(),static_cast<unsigned long long>(threads_.current),static_cast<unsigned long long>(memory.load(GuestAddress{trace_duplicate_output},x86_?32:64)));}catch(const MemoryFault&){}
    if (runtime_.image.base) memory.store(GuestAddress{x86_ ? state.fs_base + 0x34 : state.gs_base + 0x68}, 32, last_error_);
    return result;
}
std::optional<std::uint32_t> WindowsServices::invoke_service(GuestState& state, GuestMemory& memory) {
    if (!handles(state.rip)) {
        char text[96];std::snprintf(text,sizeof text,"未註冊的 Windows 服務入口 rip=0x%llx",static_cast<unsigned long long>(state.rip.value));
        throw HostCallFault(text);
    }
    if(state.rip.value==callback_return_.value+0xe0)return finish_system_call(state,memory);
    if(!x86_ && state.rip.value==callback_return_.value+detail::vectored_fast::return_offset){
        // worker 本地 VEH 派送的返回入口（vectored_fast_frame.hpp）：worker 無法完成的情形在這裡接續。呼叫下一個處理常式與 worker 相同；
        // 續行沿用 NtContinue 的 restore_user_context（可結束被跨過的回呼框架）；continue handler、全部處理常式都繼續搜尋、不可繼續
        // 的例外，則把客體堆疊上的框架轉成一般例外派送（與 finish_user_exception_entry 收到客體直接轉入的框架相同），已呼叫過的
        // 處理常式不重複呼叫，之後由完整派送進行 continue handler 或 SEH 搜尋。
        const auto info=detail::vectored_fast::inspect(memory,state,callback_return_.value);
        if(!info)throw HostCallFault("VEH 本地派送返回入口的框架不符");
        if(info->result==0 && info->called<info->count){detail::vectored_fast::call_next(state,memory,*info,state.rip.value);return std::nullopt;}
        if(info->result==UINT32_MAX && !(info->flags&1U) && exceptions_.continue_vectors.empty()){
            restore_user_context(state,memory,read_context(memory,info->stack,state));return std::nullopt;
        }
        if(info->result!=0 && info->result!=UINT32_MAX)throw HostCallFault("vectored handler 回傳值不合法");
        const auto record=info->stack+0x4d0;const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{record+24},32));
        if(count>15)throw HostCallFault("使用者例外紀錄參數超過上限");
        std::vector<std::uint64_t> parameters;for(unsigned i=0;i<count;++i)parameters.push_back(memory.load(GuestAddress{record+32+i*8},64));
        auto origin=read_context(memory,info->stack,state);
        begin_exception(origin,memory,static_cast<std::uint32_t>(memory.load(GuestAddress{record},32)),info->flags,parameters);
        auto& dispatch=exceptions_.stack.back();
        std::array<std::uint8_t,0x4d0> context{};memory.read(GuestAddress{info->stack},context);memory.write(GuestAddress{dispatch.context},context);
        std::array<std::uint8_t,0x98> bytes{};memory.read(GuestAddress{record},bytes);memory.write(GuestAddress{dispatch.record},bytes);
        dispatch.original=read_context(memory,dispatch.context,dispatch.original);dispatch.walk=dispatch.original;
        dispatch.vectors.clear();for(std::uint32_t i=0;i<info->count;++i)dispatch.vectors.push_back(memory.load(GuestAddress{info->handlers+i*8},64));
        dispatch.index=info->called;
        if(info->result==UINT32_MAX)return resume_exception(state,memory,UINT32_MAX);
        state=dispatch.original;state.rip=exception_entry_;return advance_exception(state,memory);
    }
    if(!x86_ && state.rip.value==callback_return_.value+detail::seh_fast::return_offset){
        // worker 本地 SEH 派送的返回入口（seh_fast_frame.hpp）：worker 無法完成的結果（繼續搜尋、碰撞展開、continue handler、
        // 不可繼續的例外、改了 ContextFlags）在這裡把客體堆疊上的框架轉成一般例外派送：重建到同一個處理常式框架的搜尋狀態
        // （frames、DISPATCHER_CONTEXT、展開後的 CONTEXT），再把處理常式的回傳值交給 resume_exception，與完整路徑呼叫同一個
        // 處理常式後返回的狀態相同，之後由完整派送接續（繼續往上搜尋、展開、continue handler 或未處理例外）。
        const auto info=detail::seh_fast::inspect(memory,state,callback_return_.value);
        if(!info)throw HostCallFault("SEH 本地派送返回入口的框架不符");
        const auto record=info->stack+0x4d0;const auto count=static_cast<std::uint32_t>(memory.load(GuestAddress{record+24},32));
        if(count>15)throw HostCallFault("使用者例外紀錄參數超過上限");
        std::vector<std::uint64_t> parameters;for(unsigned i=0;i<count;++i)parameters.push_back(memory.load(GuestAddress{record+32+i*8},64));
        // 原狀態以建立時的 ContextFlags 讀取（處理常式只改部分欄位時，其餘欄位仍取自例外點，與 read_exception_context 的基準相同）。
        const GuestAddress flags_at{info->stack+0x30};
        memory.store(flags_at,32,info->created_flags);auto origin=read_context(memory,info->stack,state);memory.store(flags_at,32,info->context_flags);
        begin_exception(origin,memory,static_cast<std::uint32_t>(memory.load(GuestAddress{record},32)),info->flags,parameters);
        auto& dispatch=exceptions_.stack.back();
        std::array<std::uint8_t,0x4d0> context{};memory.read(GuestAddress{info->stack},context);memory.write(GuestAddress{dispatch.context},context);
        std::array<std::uint8_t,0x98> bytes{};memory.read(GuestAddress{record},bytes);memory.write(GuestAddress{dispatch.record},bytes);
        dispatch.original=read_context(memory,dispatch.context,dispatch.original);dispatch.walk=dispatch.original;
        dispatch.vectors.clear();dispatch.stage=ExceptionStage::Search;dispatch.index=0;
        for(std::uint32_t frame=0;;++frame){
            const auto appended=append_exception_frame(state,memory,dispatch);
            if(!appended || !*appended)throw HostCallFault("SEH 本地派送無法重建處理常式框架");
            if(frame==info->frame)break;
            dispatch.walk=dispatch.frames.back().unwind.caller;dispatch.unwound=true;
        }
        const auto& unwind=dispatch.frames.back().unwind;
        if(unwind.handler!=info->handler || unwind.establisher!=info->establisher || !(unwind.handler_flags&1U))throw HostCallFault("SEH 本地派送重建的處理常式框架不符");
        prepare_handler(memory,dispatch,dispatch.frames.back(),false);
        // 處理常式可改寫 DISPATCHER_CONTEXT 與展開後的 CONTEXT（碰撞展開以此指定另一框架）：沿用客體堆疊上的內容，
        // ContextRecord 仍指向本地展開 CONTEXT 時改指派送區的副本。
        std::array<std::uint8_t,0x50> dispatcher{};memory.read(GuestAddress{info->dispatcher},dispatcher);memory.write(GuestAddress{dispatch.dispatcher},dispatcher);
        std::array<std::uint8_t,0x4d0> walk{};memory.read(GuestAddress{info->walk},walk);memory.write(GuestAddress{dispatch.walk_context},walk);
        if(memory.load(GuestAddress{dispatch.dispatcher+40},64)==info->walk)memory.store(GuestAddress{dispatch.dispatcher+40},64,dispatch.walk_context);
        return resume_exception(state,memory,info->result);
    }
    if(!stock_gui_class(state.rip.value).empty())return invoke_stock_gui(state,memory);
    if (state.rip.value >= unresolved_base_.value && state.rip.value - unresolved_base_.value < unresolved_imports_.size() * 16){
        detail::dump_main_image(memory,runtime_.image.base,runtime_.image.size);
        throw HostCallFault("呼叫尚未實作的 PE import：" + std::string(name(state.rip)));
    }
    if(state.rip.value==callback_return_.value+0x60 || state.rip.value==callback_return_.value+0x70){
        const bool dispatch=state.rip.value==callback_return_.value+0x70;
        const auto raw_target=state.reg(dispatch?Gpr::Rax:Gpr::Rcx);const auto target=x86_?static_cast<std::uint32_t>(raw_target):raw_target;
        if((x86_ && dispatch) || !guard_target(memory,target))return 0xc0000409U;
        if(guard_fast_table_.value && trace_cfg_guard()){
            ++guard_statistics.misses;
            try{
                const auto set=guard_fast_table_.value+(guard_table_index(target)&(guard_two_way()?~std::size_t{1}:~std::size_t{0}))*8;
                const auto slot=memory.load(GuestAddress{set},64);
                if(slot!=UINT64_MAX && slot!=target && (!guard_two_way() || memory.load(GuestAddress{set+8},64)!=UINT64_MAX))++guard_statistics.collisions;
            }catch(const std::exception&){}
        }
        remember_guard_target(memory,target);
        if(dispatch)state.rip=GuestAddress{target};
        else {const auto return_address=memory.load(GuestAddress{state.reg(Gpr::Rsp)},x86_?32:64);state.rip=GuestAddress{return_address};state.reg(Gpr::Rsp)+=x86_?4U:8U;}
        return std::nullopt;
    }
    if (state.rip.value == callback_return_.value+0xa0) return force_finish_thread(state,memory);
    if (state.rip.value == callback_return_.value+0x80) return exit_thread(state,memory,0);
    if (state.rip == thread_return_) {
        // _beginthread 常式為 void；返回後與 _endthread 相同以 0 結束。
        const auto& thread=threads_.items.at(threads_.current);
        return exit_thread(state, memory, thread.crt_detached_handle?0U:static_cast<std::uint32_t>(state.reg(Gpr::Rax)),true);
    }
    if (state.rip == process_exit_retry_) return finish_process(state, memory, static_cast<std::uint32_t>(state.reg(Gpr::Rcx)));
    if (state.rip == thread_start_) {
        if(await_loader(state,memory))return std::nullopt;
        auto& thread=threads_.items.at(threads_.current);
        if(suspended_start_ && threads_.current==1){
            // 初始執行緒的載入器工作已完成；進入點取自暫存器，暫停期間可被替換。
            const auto entry=state.reg(x86_?Gpr::Rax:Gpr::Rcx);
            state.rip=GuestAddress{entry};if(!x86_){state.reg(Gpr::Rcx)=peb_base_.value;state.reg(Gpr::Rdx)=entry;}
            return std::nullopt;
        }
        state.rip = GuestAddress{thread.entry};
        std::vector<GuestCallback> callbacks;
        if(!thread.skip_thread_attach){
            thread.loader_attached=true;
            callbacks=module_thread_callbacks(2);
            for (const auto target : runtime_.image.tls_callbacks) callbacks.push_back({target, {runtime_.image.base, 2, 0}, true});
        }
        if (!callbacks.empty()) start_loader_callbacks(state, memory, std::move(callbacks), Continuation::Startup);
        else (void)dispatch_user_apc(state,memory,UINT64_MAX);
        return std::nullopt;
    }
    if (state.rip == exception_entry_) return advance_exception(state, memory);
    if (state.rip == callback_return_) return resume_callback(state, memory);
    if (state.rip == startup_entry_) {
        auto initial = state; initial.rip = GuestAddress{initial_thread_entry_.value_or(
            runtime_.image.base + memory.load(GuestAddress{runtime_.image.base + memory.load(GuestAddress{runtime_.image.base + 60}, 32) + 40}, 32))};
        state = initial;
        ModuleOperation operation;operation.startup=true;operation.created=runtime_.module_order;
        return start_module_operation(state,memory,std::move(operation));
    }
    const auto index = (state.rip.value - stub_base_.value) / 16;
    if(index>=services.size()){
        const auto& descriptor=runtime_service_descriptors()[index-services.size()];
        if(await_heap_service(state,memory,descriptor))return std::nullopt;
        // CRT 執行期服務直接以 STATUS_STACK_BUFFER_OVERRUN 結束程序（_invoke_watson、無效參數等）時，記下是哪個入口與呼叫位址；
        // 部分路徑自己已記錄，重複一行無妨。不改變結束碼。
        const auto ended=invoke_runtime(state,memory,descriptor);
        if(ended && *ended==0xc0000409U)report_crt_fast_fail(state,memory,descriptor.symbol);
        return ended;
    }
    const auto& service=services[index];
    if(await_heap_service(state,memory,{"kernel32.dll",service.name,service.arguments,service.wide_arguments}))return std::nullopt;
    const auto symbol = service.name;
    const WindowsCall frame(state, memory, service.arguments,true,service.wide_arguments);
    const auto arg = [&](unsigned index) { return frame(index); };
    const auto dword = [&](unsigned index) { return static_cast<std::uint32_t>(arg(index)); };
    if (symbol == "ExitProcess") return finish_process(state, memory, dword(0));
    std::uint64_t returned = 0;
    const auto fail = [&](std::uint32_t error) { last_error_ = error; returned = 0; };
    if(symbol=="OutputDebugStringA" || symbol=="OutputDebugStringW"){
        if(!arg(0)){frame.return_to(state,0);return std::nullopt;}
        const auto text=symbol.ends_with('W')?utf16_to_utf8(read_utf16(memory,GuestAddress{arg(0)})):ansi_to_utf8(read_ansi(memory,arg(0)));
        if(debugger_attached()){
            const auto length=symbol.ends_with('W')?read_utf16(memory,GuestAddress{arg(0)}).size()+1:text.size()+1;
            auto caller=state;frame.return_to(caller,0);
            (void)emit_debug_event(caller,memory,debugger::DebugString{arg(0),static_cast<std::uint16_t>(std::min<std::size_t>(length,UINT16_MAX)),symbol.ends_with('W')});
            state=caller;return std::nullopt;
        }
        if(stderr_.size()<output_limit)stderr_.append(text,0,output_limit-stderr_.size());
        // 子程序可能長期存活；選用即時診斷時也交付偵錯字串，避免必須終止程序才看到初始化失敗原因。
        static const bool live_debug=std::getenv("X64ARM_TRACE_DEBUG_STRING")!=nullptr;
        if(live_debug){std::fwrite(text.data(),1,text.size(),stderr);std::fflush(stderr);}
    }else if (symbol == "GetStdHandle") {
        switch (dword(0)) {
        case static_cast<std::uint32_t>(-10): returned = runtime_.standard_handles[0]; break;
        case static_cast<std::uint32_t>(-11): returned = runtime_.standard_handles[1]; break;
        case static_cast<std::uint32_t>(-12): returned = runtime_.standard_handles[2]; break;
        default: returned = UINT64_MAX; last_error_ = 87; break;
        }
    } else if (symbol == "GetLastError") returned = last_error_;
    else if (symbol == "SetLastError") last_error_ = dword(0);
    else if (symbol == "GetCommandLineW") {
        if (!initialized_) throw HostCallFault("Windows command line 尚未初始化");
        returned = command_line_address_.value;
    } else if (symbol == "GetProcessHeap") returned = process_heap;
    else if(symbol=="HeapSetInformation" || symbol=="HeapQueryInformation") {
        // 類別 0 HeapCompatibilityInformation：每個 heap 記錄標準（0）或 LFH（2）前端；LFH 是配置器內部策略，
        // 設定後查詢即回報 2，只能由標準切到 LFH（不能切回），HEAP_NO_SERIALIZE 的 heap 不可啟用。
        // 類別 1 HeapEnableTerminationOnCorruption（忽略 heap 參數）與類別 3 HeapOptimizeResources（版本 1）只能設定。
        const bool query=symbol=="HeapQueryInformation";const auto information=dword(1);
        const bool known=arg(0)==process_heap || runtime_.private_heaps.contains(arg(0));
        if(!query && information==1)returned=1;
        else if(!query && information==3){
            if(!arg(2) || arg(3)<8)fail(122);
            else if(memory.load(GuestAddress{arg(2)},32)!=1)fail(87);
            else returned=1;
        }
        else if(information!=0)fail(87);
        else if(!known)fail(6);
        else if(arg(3)<4 || !arg(2)){if(query && arg(4))memory.store(GuestAddress{arg(4)},x86_?32:64,4);fail(122);}
        else if(query){
            const auto found=runtime_.heap_compatibility.find(arg(0));
            memory.store(GuestAddress{arg(2)},32,found==runtime_.heap_compatibility.end()?0U:found->second);if(arg(4))memory.store(GuestAddress{arg(4)},x86_?32:64,4);returned=1;
        } else {
            const auto mode=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(2)},32));
            if(mode!=0 && mode!=2)fail(87);
            else if(mode==2 && runtime_.unserialized_heaps.contains(arg(0)))fail(87);
            else {if(mode==2)runtime_.heap_compatibility[arg(0)]=2;returned=1;}
        }
    }
    else if(symbol=="GetProcessHeaps") {
        const auto count=runtime_.private_heaps.size()+1,capacity=static_cast<std::size_t>(dword(0)),copied=std::min(count,capacity);const unsigned unit=x86_?4:8;const std::uint8_t bits=x86_?32:64;
        if(copied && !arg(1))fail(87);
        else {memory.check(GuestAddress{arg(1)},copied*unit,Access::Write);
            if(copied){memory.store(GuestAddress{arg(1)},bits,process_heap);std::size_t i=1;for(const auto& [heap,limits]:runtime_.private_heaps){(void)limits;if(i==copied)break;memory.store(GuestAddress{arg(1)+i++*unit},bits,heap);}}
            returned=count;}
    } else if(symbol=="HeapWalk") {
        const auto heap=arg(0);const unsigned unit=x86_?4:8,size=x86_?28:40;const std::uint8_t bits=x86_?32:64;
        if(heap!=process_heap && !runtime_.private_heaps.contains(heap))fail(6);
        else if(!arg(1))fail(87);
        else {
            memory.check(GuestAddress{arg(1)},size,Access::Write);const auto previous=memory.load(GuestAddress{arg(1)},bits);
            const auto belongs=[&](std::uint64_t pointer){return heap_block_belongs(pointer,heap);};
            // 配置區的已配置區塊依 chunk 擁有者歸屬 heap，與一般區塊依位址合併列舉（x86 chunk 模式；x64 為程序堆積（含 malloc 與 HeapAlloc）與已登錄級距的私有 heap）。
            static const std::vector<std::pair<std::uint64_t,std::uint64_t>> no_guest_blocks;
            const auto& guest=guest_heap_chunked_ || (guest_heap_base_ && (heap==process_heap || guest_private_heaps_.contains(heap)))?guest_heap_allocated_blocks(memory,heap):no_guest_blocks;
            const auto guest_after=[&](std::uint64_t at){return std::upper_bound(guest.begin(),guest.end(),std::pair<std::uint64_t,std::uint64_t>{at,UINT64_MAX});};
            const bool previous_guest=previous && std::binary_search(guest.begin(),guest.end(),std::pair<std::uint64_t,std::uint64_t>{previous,0},
                [](const auto& a,const auto& b){return a.first<b.first;});
            if(previous && !previous_guest && (!allocations_.contains(previous) || !belongs(previous)))fail(87);
            else {auto block=previous?allocations_.upper_bound(previous):allocations_.begin();while(block!=allocations_.end() && !belongs(block->first))++block;
                const auto next_guest=previous?guest_after(previous):guest.begin();
                const bool use_guest=next_guest!=guest.end() && (block==allocations_.end() || next_guest->first<block->first);
                const auto entry_address=use_guest?next_guest->first:block!=allocations_.end()?block->first:0;
                const auto entry_size=use_guest?next_guest->second:block!=allocations_.end()?static_cast<std::uint64_t>(block->second):0;
                if(!use_guest && block==allocations_.end())fail(259);
                else if(entry_size>UINT32_MAX)fail(534);
                else {memory.write(GuestAddress{arg(1)},std::vector<std::uint8_t>(size));memory.store(GuestAddress{arg(1)},bits,entry_address);memory.store(GuestAddress{arg(1)+unit},32,entry_size);memory.store(GuestAddress{arg(1)+unit+6},16,4);returned=1;}
            }
        }
    }
    else if(symbol=="HeapLock" || symbol=="HeapUnlock"){
        const auto heap=arg(0);
        if(heap!=process_heap && !runtime_.private_heaps.contains(heap))fail(6);
        else if(runtime_.unserialized_heaps.contains(heap))fail(87);
        else{
            auto& lock=runtime_.heap_locks[heap];
            if(symbol=="HeapLock"){
                if(lock.recursion==UINT32_MAX)fail(534);
                else {lock.owner=threads_.current;++lock.recursion;returned=1;++guest_heap_topology_generation_;}
            }else if(lock.owner!=threads_.current || !lock.recursion)fail(288);
            else {if(!--lock.recursion)lock.owner=0;returned=1;threads_.yield=true;++guest_heap_topology_generation_;}
            const bool locked=lock.owner!=0;
            // 最後一次解鎖（或失敗的 HeapUnlock 留下的空紀錄）移除紀錄：多處快速路徑以 heap_locks.empty() 判斷沒有鎖定中的 heap，
            // 等待者以「查無紀錄或沒有擁有者」視為可取得。
            if(!locked && !lock.recursion)runtime_.heap_locks.erase(heap);
            // x64 客體 HeapAlloc／HeapFree 常式看狀態頁 +32：程序堆積被鎖定期間一律交回服務（走一般 heap）。
            if(heap==process_heap && !x86_ && guest_heap_base_ && guest_heap_state_.value)memory.store(GuestAddress{guest_heap_state_.value+32},32,locked?1U:0U);
        }
    }
    else if(symbol=="HeapCreate") {
        // HEAP_NO_SERIALIZE(1)、HEAP_GENERATE_EXCEPTIONS(4)、HEAP_CREATE_ALIGN_16(0x10000)、HEAP_CREATE_ENABLE_EXECUTE(0x40000)；
        // 本實作的區塊本來就 16 位元組對齊。其他旗標與 Windows 相同保留不用。
        if(dword(0)&~0x50005U)fail(87);
        else if(arg(1)>memory.limit() || arg(2)>UINT64_MAX-4095 || (arg(2) && arg(1)>arg(2)))fail(8);
        else if(const auto header=allocate_heap(memory,0x100);!header)fail(8);
        else {
            // handle 是 heap 開頭的位址（與 Windows 相同可讀）：私有 heap 帶 HEAP_CLASS_1，無上限者可成長。
            memory.write(GuestAddress{header},std::vector<std::uint8_t>(0x100));write_heap_header(memory,header,(dword(0)&1U)|0x1000U|(arg(2)?0U:2U));
            returned=header;runtime_.private_heaps.emplace(returned,std::pair{arg(2)?(arg(2)+4095)&~UINT64_C(4095):0,UINT64_C(0)});if(dword(0)&1)runtime_.unserialized_heaps.insert(returned);
            // 可成長私有 heap（如靜態 CRT 的 _crtheap）可改用級距配置區；有上限者維持一般 heap 的容量契約。
            if(dword(0)&4U)exception_heaps_.insert(returned);
            // 可執行 heap 的區塊放在自己的 RWX 區域，不進 chunk 級距配置區（快速路徑只處理一般頁面）。
            if(dword(0)&0x40000U)executable_heaps_.emplace(returned,ExecutableHeap{});
            else if((guest_heap_chunked_ || (!x86_ && guest_heap_base_)) && !arg(2) && guest_heap_private_requested()){
                guest_private_heaps_.emplace(returned,GuestPrivateHeap{});++guest_heap_topology_generation_;}}
    } else if(symbol=="HeapDestroy") {
        const auto heap=runtime_.private_heaps.find(arg(0));
        if(heap==runtime_.private_heaps.end())fail(6);
        else {
            if(const auto exec=executable_heaps_.find(arg(0));exec!=executable_heaps_.end()){
                for(const auto& [base,size]:exec->second.regions){(void)size;(void)nested_service(state,memory,"kernel32.dll","VirtualFree",{base,0,0x8000});}
                executable_heaps_.erase(exec);}
            exception_heaps_.erase(arg(0));std::vector<std::uint64_t> pointers;for(const auto& [pointer,owner]:runtime_.heap_owners)if(owner==arg(0))pointers.push_back(pointer);
            for(const auto pointer:pointers)(void)free_heap(memory,pointer,state);
            // 釋放時可能進入快速清單；移除 heap 前把它的區塊全部歸還，頁面與用量帳目隨之結清。
            flush_heap_quick(memory,arg(0));heap_quick_bins_.erase(arg(0));guest_heap_destroy(memory,arg(0));runtime_.private_heaps.erase(heap);runtime_.heap_locks.erase(arg(0));runtime_.unserialized_heaps.erase(arg(0));
            runtime_.heap_compatibility.erase(arg(0));(void)free_heap(memory,arg(0),state);returned=1;}
    } else if(symbol=="HeapAlloc" || symbol=="HeapReAlloc" || symbol=="HeapFree" || symbol=="HeapSize" || symbol=="HeapValidate") {
        const auto heap=arg(0),pointer=arg(2);const bool valid=heap==process_heap || runtime_.private_heaps.contains(heap);
        struct HeapPathScope {
            bool active;std::uint64_t* calls{};std::uint64_t* nanoseconds{};std::chrono::steady_clock::time_point begin;
            ~HeapPathScope(){if(active && calls){++*calls;*nanoseconds+=static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());}}
        } heap_path{trace_heap_paths(),nullptr,nullptr,trace_heap_paths()?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{}};
        if(heap_path.active){
            report_heap_paths(process_id(),allocations_.size());auto& s=heap_path_stats;
            const bool guest=guest_heap_contains(pointer) && symbol!="HeapAlloc";
            if(symbol=="HeapAlloc"){heap_path.calls=&s.guest_alloc;heap_path.nanoseconds=&s.guest_alloc_ns;}
            else if(symbol=="HeapFree" && guest){heap_path.calls=&s.guest_free;heap_path.nanoseconds=&s.guest_free_ns;}
            else if(symbol=="HeapFree"){heap_path.calls=&s.general_free;heap_path.nanoseconds=&s.general_free_ns;
                if(const auto found=allocations_.find(pointer);found!=allocations_.end() && found->second>4096)++s.general_large_free;}
            else {heap_path.calls=&s.other;heap_path.nanoseconds=&s.other_ns;}
            if(symbol=="HeapAlloc" || symbol=="HeapFree"){
                using namespace detail::guest_heap_layout;
                const bool key_free=symbol=="HeapFree";
                std::uint64_t key_size=UINT64_MAX;
                if(!key_free)key_size=arg(2);
                else if(guest){try{key_size=guest_heap_block_size(memory,pointer);}catch(const MemoryFault&){}}
                else if(const auto key_found=allocations_.find(pointer);key_found!=allocations_.end())key_size=key_found->second;
                const auto key_private=guest_private_heaps_.find(heap);
                const unsigned key_kind=heap==process_heap?0U:!runtime_.private_heaps.contains(heap)?3U:
                    key_private!=guest_private_heaps_.end() && !key_private->second.heads.empty()?1U:2U;
                const unsigned key_bucket=key_size==UINT64_MAX?4U:key_size<=1024?0U:key_size<=guest_heap_small_limit+guest_heap_aligned_header?1U:
                    key_size<=guest_heap_limit+guest_heap_aligned_header?2U:3U;
                unsigned key_empty=0;
                if(!key_free && key_bucket<3U){
                    const auto key_class=guest_heap_class(std::max(UINT64_C(1),key_size));
                    try{
                        if(key_kind==0U && guest_heap_state_.value)key_empty=memory.load(GuestAddress{guest_heap_state_.value+guest_heap_heads+key_class*8},64)==0;
                        else if(key_kind==1U)key_empty=key_class>=key_private->second.heads.size() || !key_private->second.heads[static_cast<std::size_t>(key_class)];
                    }catch(const MemoryFault&){}
                }
                ++heap_path_keys[(key_free?1U:0U)|key_kind<<1|(static_cast<std::uint64_t>(arg(1))&0xffU)<<3|static_cast<std::uint64_t>(key_bucket)<<11|
                    static_cast<std::uint64_t>(key_empty)<<14];
                if(key_bucket==3U)++heap_path_large[(key_free?1U:0U)|key_kind<<1|key_size<<3];
                if(!x86_)try{++heap_path_callers[memory.load(GuestAddress{state.reg(Gpr::Rsp)},64)|(key_free?UINT64_C(1)<<63:0)];}catch(const MemoryFault&){}
            }
        }
        const auto allocation=allocations_.find(pointer);const auto owner=runtime_.heap_owners.find(pointer);
        const bool owned=allocation!=allocations_.end() && (owner==runtime_.heap_owners.end()?heap==process_heap:owner->second==heap);
        const auto flags_value=dword(1);const auto allowed=symbol=="HeapAlloc"?9U:symbol=="HeapReAlloc"?0x19U:1U;
        // HEAP_GENERATE_EXCEPTIONS（呼叫旗標或建立 heap 時指定）：配置成功照常返回，失敗時引發 STATUS_NO_MEMORY（不回 NULL）。
        const bool generate_exceptions=valid && (symbol=="HeapAlloc" || symbol=="HeapReAlloc") && ((flags_value&4U) || exception_heaps_.contains(heap));
        const auto masked_flags=flags_value&~4U;
        const auto raise_no_memory=[&]()->std::optional<std::uint32_t>{
            auto caller=state;frame.return_to(caller,0);const std::array<std::uint64_t,0> none{};
            begin_exception(caller,memory,0xc0000017U,0,none);state=caller;return std::nullopt;};
        if(const auto exec=executable_heaps_.find(heap);exec!=executable_heaps_.end()){
            // 可執行 heap：16 位元組級距，首次適配；不足時以 64 KiB 為單位取得 PAGE_EXECUTE_READWRITE 區域。
            auto& h=exec->second;
            const auto take=[&](std::uint64_t requested)->std::uint64_t {
                const auto block=(std::max<std::uint64_t>(requested,1)+15)&~UINT64_C(15);
                if(requested>memory.limit())return 0;
                auto it=std::find_if(h.free.begin(),h.free.end(),[&](const auto& range){return range.second>=block;});
                if(it==h.free.end()){
                    const auto region=(block+0xffff)&~UINT64_C(0xffff);
                    const auto base=nested_service(state,memory,"kernel32.dll","VirtualAlloc",{0,region,0x3000,0x40});
                    if(!base)return 0;
                    h.regions.emplace_back(base,region);it=h.free.emplace(base,region).first;
                }
                const auto address=it->first,available=it->second;h.free.erase(it);
                if(available>block)h.free.emplace(address+block,available-block);
                h.used.emplace(address,std::pair{requested,block});
                memory.fill(GuestAddress{address},0,static_cast<std::size_t>(block));
                return address;};
            const auto give_back=[&](std::uint64_t address){
                const auto used=h.used.find(address);auto begin=address,size=used->second.second;h.used.erase(used);
                auto next=h.free.lower_bound(begin);
                if(next!=h.free.begin()){const auto previous=std::prev(next);if(previous->first+previous->second==begin){begin=previous->first;size+=previous->second;h.free.erase(previous);}}
                next=h.free.lower_bound(begin);
                if(next!=h.free.end() && begin+size==next->first){size+=next->second;h.free.erase(next);}
                h.free.emplace(begin,size);};
            const auto found=h.used.find(pointer);
            if(symbol=="HeapValidate")returned=!(flags_value&~1U) && validate_heap(memory,heap,pointer);
            else if(masked_flags&~allowed){fail(87);if(symbol=="HeapSize")returned=x86_?UINT32_MAX:UINT64_MAX;}
            else if(symbol=="HeapAlloc"){returned=take(arg(2));if(!returned){if(generate_exceptions)return raise_no_memory();fail(8);}}
            else if(!pointer && symbol=="HeapFree")returned=1;
            else if(found==h.used.end()){fail(87);if(symbol=="HeapSize")returned=x86_?UINT32_MAX:UINT64_MAX;}
            else if(symbol=="HeapFree"){give_back(pointer);returned=1;}
            else if(symbol=="HeapSize")returned=found->second.first;
            else if(arg(3)<=found->second.second){
                // 縮小或仍在原區塊內：原地調整；HEAP_ZERO_MEMORY 時新增的部分清零（區塊其餘部分本來就是 0 或舊資料）。
                if((flags_value&8U) && arg(3)>found->second.first)memory.fill(GuestAddress{pointer+found->second.first},0,static_cast<std::size_t>(arg(3)-found->second.first));
                found->second.first=arg(3);returned=pointer;}
            else if(flags_value&0x10U){if(generate_exceptions)return raise_no_memory();fail(8);}
            else {
                const auto old_size=found->second.first;const auto moved=take(arg(3));
                if(!moved){if(generate_exceptions)return raise_no_memory();fail(8);}
                else {std::vector<std::uint8_t> bytes(static_cast<std::size_t>(old_size));memory.read(GuestAddress{pointer},bytes);memory.write(GuestAddress{moved},bytes);give_back(pointer);returned=moved;}
            }
            frame.return_to(state,returned);return std::nullopt;
        }
        // 驗證失敗不設定 LastError，也不能先以尺寸查詢解讀尚未驗證的指標。
        if(symbol=="HeapValidate")returned=valid && !(flags_value&~allowed) && validate_heap(memory,heap,pointer);
        else if(!valid || (masked_flags&~allowed)){fail(87);if(symbol=="HeapSize")returned=x86_?UINT32_MAX:UINT64_MAX;}
        else if(symbol=="HeapAlloc"){
            // x86 process heap 與可成長私有 heap 的小型配置由 chunk 級距配置區提供（O(1) 串列，不經位址搜尋與
            // 存活物件樹）；HeapFree／HeapSize／HeapReAlloc／HeapValidate 依位址與 chunk 擁有者辨識這些區塊。
            // 不足時沿用一般 heap。HeapLock 期間（含持有者自己的配置）改走一般 heap，讓鎖定中的 HeapWalk 與既有登錄一致。
            const auto heap_lock=runtime_.heap_locks.find(heap);
            const bool heap_locked=heap_lock!=runtime_.heap_locks.end() && heap_lock->second.owner;
            // x64 的程序堆積同樣取自 malloc 共用的配置區（UCRT 本來就以程序堆積配置）；已登錄級距的可成長私有 heap 亦同（HeapCreate）。
            static const bool x64_heap=[] {const auto* value=std::getenv("X64ARM_GUEST_HEAPALLOC");return !value || std::string_view(value)!="0";}();
            if((guest_heap_chunked_ || (guest_heap_base_ && (heap!=process_heap || x64_heap))) && !heap_locked && !(flags_value&~9U) &&
               (heap==process_heap || guest_heap_private_ready(heap)))
                if(const auto block=guest_heap_allocate(memory,std::max<std::uint64_t>(UINT64_C(1),arg(2)),heap)){
                    if(flags_value&8U)memory.fill(GuestAddress{block},0,static_cast<std::size_t>(std::max<std::uint64_t>(UINT64_C(1),arg(2))));
                    returned=block;
                }
            if(!returned){
                if(heap_path.active){heap_path.calls=&heap_path_stats.general_alloc;heap_path.nanoseconds=&heap_path_stats.general_alloc_ns;
                    auto& st=heap_path_stats;
                    if(heap!=process_heap){++st.skip_heap;st.last_heap=heap;}else if(heap_locked)++st.skip_locked;else if(flags_value&~9U){++st.skip_flags;st.last_flags=flags_value;}else ++st.skip_full;}
                returned=allocate_heap(memory,arg(2),heap);
            }
        }
        else if(guest_heap_contains(pointer) && guest_heap_owner(memory,pointer)==heap){
            // malloc 配置區區塊同屬 process heap：與 UCRT 相同可經 Heap* API 查詢、重配或釋放；私有 heap 的區塊依 chunk 擁有者歸屬。
            const auto size=guest_heap_block_size(memory,pointer);
            if(symbol=="HeapFree"){guest_heap_free(memory,pointer);returned=1;}
            else if(symbol=="HeapSize")returned=size;
            else if(arg(3)<=size)returned=pointer;
            else if(!(flags_value&0x10)){
                returned=allocate_heap(memory,arg(3),heap);
                if(returned){std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));memory.read(GuestAddress{pointer},bytes);
                    memory.write(GuestAddress{returned},bytes);
                    if(flags_value&8)memory.write(GuestAddress{returned+size},std::vector<std::uint8_t>(static_cast<std::size_t>(arg(3)-size),0));
                    guest_heap_free(memory,pointer);}
            }
        }
        else if(!owned && (pointer || symbol!="HeapFree")){fail(87);if(symbol=="HeapSize")returned=x86_?UINT32_MAX:UINT64_MAX;}
        else if(symbol=="HeapFree")returned=free_heap(memory,pointer,state);
        else if(symbol=="HeapSize")returned=allocation->second;
        else if(arg(3)<=allocation->second)returned=pointer;
        else if(!(flags_value&0x10))returned=reallocate_heap(memory,pointer,arg(3),state);
        if(generate_exceptions && !returned && valid && !(masked_flags&~allowed))return raise_no_memory();
    } else if (symbol == "CreateFileW" || symbol=="CreateFileA" || symbol=="CreateFile2") {
        // 診斷：X64ARM_TRACE_FILE_OPEN=1 列出開檔路徑、存取／共用／建立方式與結果（含 LastError）。
        static const bool trace_open=std::getenv("X64ARM_TRACE_FILE_OPEN")!=nullptr;
        if(trace_open){
            std::string path;
            try{for(std::uint64_t at=arg(0),n=0;n<520;++n){const auto c=memory.load(GuestAddress{at+n*(symbol=="CreateFileA"?1:2)},symbol=="CreateFileA"?8:16);if(!c)break;path.push_back(c<128?static_cast<char>(c):'?');}}catch(const MemoryFault&){path="<fault>";}
            const auto access=static_cast<std::uint32_t>(arg(1)),share=static_cast<std::uint32_t>(arg(2)),disposition=symbol=="CreateFile2"?static_cast<std::uint32_t>(arg(3)):static_cast<std::uint32_t>(arg(4));
            auto outcome=invoke_file_open(state,memory,{"kernel32.dll",symbol,symbol=="CreateFile2"?5U:7U});
            std::fprintf(stderr,"[file_open] %.*s path=%s access=%#x share=%#x disposition=%u result=%#llx error=%u\n",static_cast<int>(symbol.size()),symbol.data(),path.c_str(),access,share,disposition,
                static_cast<unsigned long long>(state.reg(Gpr::Rax)),last_error_);
            return outcome;
        }
        return invoke_file_open(state,memory,{"kernel32.dll",symbol,symbol=="CreateFile2"?5U:7U});
    } else if (symbol == "CloseHandle") {
        if(console_screen_count_ && console_screen_handle(arg(0))){close_console_screen(arg(0));returned=1;}
        else return invoke_file_close(state,memory,{"kernel32.dll",symbol,1});
    } else if (symbol == "GetFileSizeEx") {
        if(const auto native=invoke_native_file_information(state,memory,{"kernel32.dll",symbol,2})){frame.return_to(state,*native);return std::nullopt;}
        const auto file=file_handle_information(arg(0));
        if(file.error)fail(file.error);
        else if(!arg(1))fail(87);
        else {memory.store(GuestAddress{arg(1)},64,file.metadata.size);returned=1;}
    } else if (symbol == "SetFilePointerEx") {
        if(const auto value=invoke_native_file_position(state,memory,{"kernel32.dll",symbol,4,2})){frame.return_to(state,*value);return std::nullopt;}
        const auto found = files_.find(arg(0));
        if (found == files_.end()) fail(6);
        else if(found->second.serial || found->second.hid)fail(1);
        else {
            const auto position_guard=runtime_.win_file_positions.at(found->second.object).lock();
            const auto method = dword(3);
            const auto distance = arg(1);
            __int128 position = std::bit_cast<std::int64_t>(distance);
            if (method != 0) {
                if(found->second.native)found->second.metadata=found->second.native->information().metadata;
                position += method == 1 ? runtime_.win_file_positions.at(found->second.object) : found->second.metadata.size;
            }
            if (method > 2) fail(87);
            else if (position < 0) fail(131);
            else if (position > INT64_MAX) fail(87);
            else {
                if (arg(2)) memory.store(GuestAddress{arg(2)}, 64, static_cast<std::uint64_t>(position));
                runtime_.win_file_positions.at(found->second.object) = static_cast<std::uint64_t>(position); returned = 1;
            }
        }
    } else if(symbol=="CreatePipe"){
        return invoke_file_io(state,memory,{"kernel32.dll",symbol,4,0,0,8});
    } else if (symbol == "ReadFile" || symbol == "WriteFile" || symbol=="ReadFileEx" || symbol=="WriteFileEx") {
        return invoke_file_readwrite(state,memory,{"kernel32.dll",symbol,5});
    } else throw HostCallFault("服務名稱尚未實作");
    frame.return_to(state, returned);
    return std::nullopt;
}
std::optional<std::uint32_t> WindowsServices::invoke_file_readwrite(GuestState& state,GuestMemory& memory,const WindowsServiceDescriptor& service) {
    const WindowsCall frame(state,memory,service);const auto arg=[&](unsigned i){return frame(i);};
    bool guest_call_started=false;const bool outermost=std::exchange(direct_file_io_,false);
    if(const auto value=invoke_native_file_io(state,memory,service,outermost?&guest_call_started:nullptr)){frame.return_to(state,*value);return std::nullopt;}
    if(guest_call_started)return std::nullopt; // 已啟動對掛勾的呼叫，由回呼返回接續。
    const auto dword=[&](unsigned i){return static_cast<std::uint32_t>(arg(i));};const auto symbol=service.symbol;
    const bool native=service.family=="internal-nt-file";const auto key=native?dword(5):0U;
    std::uint64_t returned=0;const auto fail=[&](std::uint32_t error){last_error_=error;returned=0;};
    const unsigned unit=x86_?4:8;const std::uint8_t bits=x86_?32:64;
    const bool extended=symbol.ends_with("Ex"),writing=symbol.starts_with("Write");const auto handle=arg(0),overlapped=arg(extended?3:4),count_pointer=extended?0:arg(3);const auto count=dword(2);
    const auto found=files_.find(handle);const bool standard=handle>=0x100 && handle<=0x102 && standard_open_[handle-0x100];
    if(found!=files_.end() && (found->second.pipe || found->second.serial || found->second.hid))return invoke_file_io(state,memory,service);
    if(found!=files_.end() && found->second.usb){if(count_pointer)memory.store(GuestAddress{count_pointer},32,0);fail(1);} // WinUSB 裝置 handle 只經 WinUsb_* 傳輸。
    else if(extended && (!overlapped || !arg(4)))fail(87);
    else if(extended && (standard || (found!=files_.end() && ((found->second.mode&0x30) || found->second.completion_port))))fail(87);
    else if((extended || (native && arg(8))) && (threads_.items.at(threads_.current).apcs.size()+static_cast<std::size_t>(std::count_if(pending_file_io_.begin(),pending_file_io_.end(),[&](const auto& io){return io.thread==threads_.current && io.routine;}))>=1024))fail(8);
    else if (!count_pointer && !overlapped) fail(87);
    else if (!standard && found==files_.end()) {if(count_pointer)memory.store(GuestAddress{count_pointer},32,0);fail(6);}
    else if (standard && ((writing && handle==0x100) || (!writing && handle!=0x100))) fail(5);
    else if (!standard && ((found->second.metadata.attributes&0x10) || (writing?!(found->second.access&(0x40000000U|2U|4U)):!(found->second.access&(0x80000000U|1U))))) {if(count_pointer)memory.store(GuestAddress{count_pointer},32,0);fail(5);}
    else {
        // 同步客體記憶體 fault 必須在 count／signal／position 變更前派送。
        // OVERLAPPED 的搬移錯誤則保留後方 NTSTATUS／completion／998 契約。
        if(!overlapped){
            auto extent=std::uint64_t{count};
            if(!writing && !standard){const auto size=found->second.native?found->second.native->current_size():found->second.bytes->size();
                const auto offset=runtime_.win_file_positions.at(found->second.object);extent=std::min<std::uint64_t>(count,size>offset?size-offset:0);}
            memory.check(GuestAddress{arg(1)},static_cast<std::size_t>(extent),writing?Access::Read:Access::Write);
        }
        if(count_pointer){memory.check(GuestAddress{count_pointer},4,Access::Write);memory.store(GuestAddress{count_pointer},32,0);}
        const auto position_guard=standard?std::shared_ptr<void>{}:runtime_.win_file_positions.at(found->second.object).lock();
        // FilePosition 的隱含轉型若與 int 分支混用，會截成有號 32 位元；同步大檔 I/O 必須保留完整游標。
        std::uint64_t offset=standard?UINT64_C(0):static_cast<std::uint64_t>(runtime_.win_file_positions.at(found->second.object)),event=0;
        if(overlapped) {
            memory.check(GuestAddress{overlapped},x86_?20:32,Access::Write);offset=memory.load(GuestAddress{overlapped+2*unit},64);event=extended?0:memory.load(GuestAddress{overlapped+(x86_?16:24)},bits)&~UINT64_C(1);
            if(event && (!runtime_.wait_objects.contains(event) || runtime_.wait_objects.at(event).kind!=WaitObject::Kind::Event)) {fail(6);frame.return_to(state,returned);return std::nullopt;}
            if(native && event)runtime_.wait_objects.at(event).set_signal(false);
        }
        if(!standard)set_file_io_signaled(handle,false);
        if(standard && !writing && count) {
            memory.check(GuestAddress{arg(1)},count,Access::Write);
            if(!await_standard_input(state,memory,1))return std::nullopt;
        }
        auto extent=std::uint64_t{count};
        if(!writing) {
            const auto size=standard?runtime_.standard_input.bytes.size():found->second.native?found->second.native->current_size():found->second.bytes->size();
            const auto position=standard?runtime_.standard_input.position:offset;extent=std::min<std::uint64_t>(count,size>position?size-position:0);
        }
        FileIoResult io;
        if(!standard && found->second.native){
            auto& file=found->second;
            if(writing && (offset==UINT64_MAX || (!(file.access&(0x40000000U|2U)) && (file.access&4U))))offset=file.native->current_size();
            // 整體範圍先檢查，避免後段的鎖衝突造成先寫入前段。
            io.error=file.native->validate_io(offset,count,writing,key);
        }
        process_io::Batch io_request(writing?process_io::Kind::Write:process_io::Kind::Read);
        // 診斷：X64ARM_TRACE_FILE_IO_TIMING=<毫秒> 時，單次讀寫超過門檻就列出 check／宿主 I/O／客體記憶體搬移各自的時間。
        static const std::uint64_t io_timing_threshold=[] {const auto* value=std::getenv("X64ARM_TRACE_FILE_IO_TIMING");
            return value?static_cast<std::uint64_t>(std::strtoull(value,nullptr,10))*1000U:UINT64_C(0);}();
        std::uint64_t timing_check=0,timing_host=0,timing_guest=0;const auto timing_now=[]{
            return io_timing_threshold?std::chrono::steady_clock::now():std::chrono::steady_clock::time_point{};};
        const auto timing_since=[](auto start){return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count());};
        if(!io.error)try{
            {const auto started=timing_now();memory.check(GuestAddress{arg(1)},static_cast<std::size_t>(extent),writing?Access::Read:Access::Write);if(io_timing_threshold)timing_check+=timing_since(started);}
            // worker 已在鎖外預讀（file_read_prefetch.hpp）且同一執行緒、handle、緩衝、長度、OVERLAPPED、位移與檔案物件都吻合時，
            // 略過宿主讀取，其餘完成流程照常。紀錄一律取出（不吻合即捨棄），讀到的位元組數須等於目前可讀長度，否則照常重讀。
            std::optional<std::uint64_t> prefetched;std::shared_ptr<const std::uint8_t[]> prefetched_data;
            if(overlapped && !writing && !standard && !extended && !native && found->second.native){
                file_read_prefetch::note(file_read_prefetch::CoordinatorCandidate);
                auto entry=file_read_prefetch::take(this,x86_?state.fs_base:state.gs_base);
                if(entry && entry->handle==handle && entry->buffer==arg(1) &&
                   entry->overlapped==overlapped && entry->offset==offset && entry->count==count && entry->object==found->second.object &&
                   entry->file==found->second.native.get() && entry->bytes==extent){prefetched=entry->bytes;prefetched_data=std::move(entry->data);file_read_prefetch::note(file_read_prefetch::CoordinatorHit);}
                else file_read_prefetch::note(entry?file_read_prefetch::CoordinatorMismatch:file_read_prefetch::CoordinatorEmpty);
            }
            if(!standard && found->second.native && found->second.native->null_device()){
                // NUL 沒有 payload；沿用後續 count、IOSB、APC、event 與 IOCP 完成契約。
                io.bytes=writing?count:0;process_io::record(writing?process_io::Kind::Write:process_io::Kind::Read,io.bytes);
            }else if(prefetched){
                // worker 讀進宿主暫存（目的範圍不可直接寫入）：以一般客體寫入搬入；寫入故障照常回報 998。
                if(prefetched_data && *prefetched)memory.write(GuestAddress{arg(1)},std::span<const std::uint8_t>(prefetched_data.get(),static_cast<std::size_t>(*prefetched)));
                io.bytes=*prefetched;process_io::record(process_io::Kind::Read,io.bytes);
            }else{
            // 協調者在整段同步 pread 期間保護映射，只借用已驗證的可寫私人連續區。
            // 不能把借用帶到鎖外預讀，或略過 COW、可執行頁與共用檢視的寫入處理。
            static const bool direct_read=[]{
                const auto* value=std::getenv("X64ARM_FILE_DIRECT_BUFFER");
                return !value || std::string_view(value)!="0";
            }();
            std::span<std::uint8_t> direct;
            if(direct_read && extent && !writing && !standard && found->second.native)
                direct=memory.native_private_span(GuestAddress{arg(1)},static_cast<std::size_t>(extent),permission(Access::Write));
            // 兩條路徑維持相同的分段大小及短讀契約。
            const auto limit=static_cast<std::size_t>(std::min<std::uint64_t>(extent,1024U*1024U));
            std::vector<std::uint8_t> buffer(direct.empty()?limit:0);
            bool first=true;
            while(first || io.bytes<extent){
                first=false;const auto length=static_cast<std::size_t>(std::min<std::uint64_t>(extent-io.bytes,limit));
                auto part=direct.empty()?std::span(buffer).first(length):direct.subspan(static_cast<std::size_t>(io.bytes),length);
                if(writing)memory.read(GuestAddress{arg(1)+io.bytes},part);FileIoResult transferred;
                if(standard && writing)transferred=write_standard_output(static_cast<unsigned>(handle-0x100),part);
                else if(standard){auto& input=runtime_.standard_input;transferred.bytes=std::min<std::uint64_t>(length,input.bytes.size()-input.position);std::copy_n(input.bytes.begin()+static_cast<std::ptrdiff_t>(input.position),static_cast<std::size_t>(transferred.bytes),part.begin());input.position+=transferred.bytes;process_io::record(process_io::Kind::Read,transferred.bytes);}
                else if(found->second.native){const auto started=timing_now();transferred=writing?found->second.native->write(part,offset+io.bytes,key):found->second.native->read(part,offset+io.bytes,key);if(io_timing_threshold)timing_host+=timing_since(started);}
                else if(writing)transferred.error=5;
                else{const auto& bytes=*found->second.bytes;const auto position=static_cast<std::size_t>(std::min<std::uint64_t>(offset+io.bytes,bytes.size()));transferred.bytes=std::min<std::uint64_t>(length,bytes.size()-position);std::copy_n(bytes.begin()+static_cast<std::ptrdiff_t>(position),static_cast<std::size_t>(transferred.bytes),part.begin());process_io::record(process_io::Kind::Read,transferred.bytes);}
                if(!writing && transferred.bytes && direct.empty()){const auto started=timing_now();memory.write(GuestAddress{arg(1)+io.bytes},part.first(static_cast<std::size_t>(transferred.bytes)));if(io_timing_threshold)timing_guest+=timing_since(started);}
                io.bytes+=transferred.bytes;io.error=transferred.error;if(io.error || transferred.bytes<length || !length)break;
            }
            }
            if(writing && !standard && found->second.native && io.bytes)found->second.metadata=found->second.native->information().metadata;
        }catch(const std::bad_alloc&){io.error=8;}catch(const MemoryFault&){io.error=998;}
        if(io_timing_threshold && timing_check+timing_host+timing_guest>=io_timing_threshold)
            std::fprintf(stderr,"file_io_timing op=%.*s bytes=%llu check_us=%llu host_us=%llu guest_us=%llu\n",static_cast<int>(symbol.size()),symbol.data(),
                static_cast<unsigned long long>(io.bytes),static_cast<unsigned long long>(timing_check),static_cast<unsigned long long>(timing_host),static_cast<unsigned long long>(timing_guest));
        // 診斷：X64ARM_TRACE_FILE_READ=<路徑片段> 時，記錄符合檔案每次同步讀寫的位移、長度與宿主時間。
        if(static const char* const read_trace=std::getenv("X64ARM_TRACE_FILE_READ");read_trace && *read_trace && !standard &&
           found->second.path.find(read_trace)!=std::string::npos)
            std::fprintf(stderr,"file_read_trace pid=%u op=%.*s path=%s offset=%llu count=%u bytes=%llu overlapped=%d unix_us=%lld\n",process_id(),
                static_cast<int>(symbol.size()),symbol.data(),found->second.path.c_str(),static_cast<unsigned long long>(offset),count,
                static_cast<unsigned long long>(io.bytes),overlapped?1:0,static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count()));
        if(io.error && std::getenv("X64ARM_TRACE_FILE_ERRORS"))std::fprintf(stderr,"[file_io] %.*s handle=%llu offset=%llu count=%u transferred=%llu error=%u\n",static_cast<int>(symbol.size()),symbol.data(),static_cast<unsigned long long>(handle),static_cast<unsigned long long>(offset),count,static_cast<unsigned long long>(io.bytes),io.error);
        if(count_pointer)memory.store(GuestAddress{count_pointer},32,io.bytes);
        if(!io.error && !standard && (!overlapped || (found->second.mode&0x30)))runtime_.win_file_positions.at(found->second.object)=offset+io.bytes;
        if(overlapped) {
            if(!writing && !io.error && !io.bytes && count)io.error=38;
            const auto status=file_io_status(io.error);
            memory.store(GuestAddress{overlapped},bits,status);memory.store(GuestAddress{overlapped+unit},bits,io.bytes);if(event)runtime_.wait_objects.at(event).set_signal(true);
            if(native){
                PendingFileIo completed;completed.kind=writing?PendingFileIo::Kind::Write:PendingFileIo::Kind::Read;
                completed.handle=handle;completed.thread=threads_.current;completed.event=memory.load(GuestAddress{overlapped+(x86_?16:24)},bits);completed.native_iosb=arg(6);completed.native_context=arg(7);completed.routine=arg(8);
                completed.result={static_cast<std::uint32_t>(io.bytes),io.error};complete_file_io(memory,completed,status);
            }else if(!extended && !io.error && !standard && ((found->second.mode&0x30) || !(found->second.completion_modes&1)) && !(memory.load(GuestAddress{overlapped+(x86_?16:24)},bits)&1)) {
                const auto port=runtime_.completion_ports.find(found->second.completion_port);
                if(port!=runtime_.completion_ports.end())port->second.packets.push_back({found->second.completion_key,overlapped,status,static_cast<std::uint32_t>(io.bytes)});
            }
        }
        if(!standard)set_file_io_signaled(handle,true);
        if(extended && (!io.error || io.error==234)){
            threads_.items.at(threads_.current).apcs.push_back({arg(4),{io.error,io.bytes,overlapped}});returned=1;last_error_=io.error;threads_.yield=true;
        }else if(io.error)fail(io.error);else returned=1;
    }
    frame.return_to(state,returned);return std::nullopt;
}
}
