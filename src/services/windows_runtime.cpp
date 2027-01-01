#include "process_exit_trace.hpp"
#include "native_segments.hpp"
#include "crt_string_copy.hpp"
#include "callback_return_sites.hpp"
#include "visible_processors.hpp"
#include "windows_callback_stack.hpp"
#include "windows_forced_thread_stop.hpp"
#include "windows_thread_segments.hpp"
#include "component_category_defaults.hpp"
#include "system_registry_defaults.hpp"
#include "guest_environment_request.hpp"
#include "x64arm/windows_services.hpp"
#include "kernel_identity_layout.h"
#include "windows_api_set_namespace.hpp"
#include "crt_program_data.hpp"
#include "crt_guest_buffer.hpp"
#include "crt_stream_text.hpp"
#include "x64arm/windows_version.hpp"
#include "process_manifest.hpp"
#include "ansi_codepage.hpp"
#include "resource_directory.hpp"
#include "x64arm/interpreter.hpp"
#include "service_callback_task.hpp"
#include "crt_exit_exports.hpp"
#include "crt_exit_chain.hpp"
#include "crt_onexit_table.hpp"
#include "guest_crt_state.h"
#include "crt_mbcs.hpp"
#include "crt_format_contract.h"
#include "crt_output_format_guest.hpp"
#include "message_insert.hpp"
#include "crt_nonfinite_format.hpp"
#include "guest_heap_layout.hpp"
#include "heap_state_writer.hpp"
#include "heap_large_stats.hpp"
#include "guest_tls.hpp"
#include "msvcp_tss.hpp"
#include "gui_paint_region.hpp"
#include "windows_loader_lock.hpp"
#include "windows_memory_diagnostics.hpp"
#include "windows_process_parameter_layout.hpp"
#include "x64arm/startup_profile.hpp"
#include "windows_runtime_catalog.hpp"
namespace x64arm::detail {const WindowsServiceDescriptor* runtime_stub_descriptor(GuestAddress,GuestAddress) noexcept;}
#include "windows_crt_character.hpp"
#include "windows_locale_data.hpp"
#include "crt_os_error.hpp"
#include "x64arm/process_debugger.hpp"
#include "x64arm/windows_raw_input.hpp"
#include "x64arm/windows_pointer.hpp"
#include "x64arm/windows_icon.hpp"
#include "x64arm/windows_default_environment.hpp"
#include "processor_environment.hpp"
#include "x64arm/windows_paths.hpp"
#include "x64arm/unicode.hpp"
#include "x64arm/network_registry.hpp"
#include "x64arm/windows_unwind.hpp"
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#include <algorithm>
#include <unordered_set>
#include <atomic>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <bit>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <unistd.h>
#include <cstdlib>
#include <functional>
#include <limits>
#include <random>
#include <sstream>

namespace x64arm {
std::span<const WindowsServiceDescriptor> icu_charset_detection_service_descriptors();
std::span<const WindowsServiceDescriptor> icu_region_service_descriptors();
std::span<const WindowsServiceDescriptor> icu_idna_service_descriptors();
std::span<const WindowsServiceDescriptor> icu_time_scale_service_descriptors();
std::span<const WindowsServiceDescriptor> icu_numbering_system_service_descriptors();
std::span<const WindowsServiceDescriptor> icu_gender_service_descriptors();
std::span<const WindowsServiceDescriptor> icu_display_names_service_descriptors();
std::span<const WindowsServiceDescriptor> icu_resources_service_descriptors();
std::span<const WindowsServiceDescriptor> icu_converter_selector_service_descriptors();
std::span<const WindowsServiceDescriptor> icu_spoof_service_descriptors();
std::span<const WindowsServiceDescriptor> icu_regex_service_descriptors();
std::span<const WindowsServiceDescriptor> icu_message_service_descriptors();
}

namespace x64arm {
namespace detail {void fls_trace_record(std::uint64_t,std::size_t,std::uint64_t) noexcept;}
std::span<const WindowsServiceDescriptor> com_marshal_service_descriptors();
std::span<const WindowsServiceDescriptor> print_dialog_service_descriptors();
std::uint64_t WindowsServices::current_invalid_parameter_handler() const {
    const auto found=threads_.items.find(threads_.current);
    return found!=threads_.items.end() && found->second.invalid_parameter_handler?found->second.invalid_parameter_handler:runtime_.invalid_parameter_handler;
}

namespace {
bool crt_format_symbol(std::string_view symbol) noexcept;
std::span<const WindowsServiceDescriptor> crt_format_variant_descriptors();
std::vector<WindowsServiceDescriptor> legacy_output_descriptors(std::span<const WindowsServiceDescriptor>);
}
std::span<const WindowsServiceDescriptor> runtime_service_descriptors() {return WindowsServices::runtime_service_table();}
std::span<const WindowsServiceDescriptor> WindowsServices::runtime_service_table() {return runtime_catalog().table;}
const WindowsServices::RuntimeCatalog& WindowsServices::runtime_catalog() {
    static constexpr WindowsServiceDescriptor table[]{
        {"kernel32.dll", "TlsAlloc", 0}, {"kernel32.dll", "TlsFree", 1}, {"kernel32.dll", "TlsGetValue", 1}, {"kernel32.dll", "TlsGetValue2", 1}, {"kernel32.dll", "TlsSetValue", 2},
        
        
        {"kernel32.dll", "SetUnhandledExceptionFilter", 1}, 
        {"kernel32.dll", "FatalAppExitA", 2}, {"kernel32.dll", "FatalAppExitW", 2},
        {"kernel32.dll", "GetProcessUserModeExceptionPolicy", 1}, {"kernel32.dll", "SetProcessUserModeExceptionPolicy", 1},
        
        
        {"kernel32.dll", "GetCommandLineA", 0}, {"kernel32.dll", "GetCurrentProcessId", 0},
        {"kernel32.dll", "GetACP", 0}, {"kernel32.dll", "GetStartupInfoA", 1}, {"kernel32.dll", "GetStartupInfoW", 1},
        {"msvcrt.dll", "_get_environ", 1,0,0,0,true}, {"msvcrt.dll", "_get_wenviron", 1,0,0,0,true},
        {"ucrtbase.dll", "_query_app_type", 0,0,0,0,true},
        {"crt", "__p___argc", 0}, {"crt", "__p___argv", 0}, {"crt", "__p__environ", 0},
        {"crt", "_get_printf_count_output", 0}, {"crt", "_set_printf_count_output", 1},
        {"crt", "_set_fmode", 1}, {"crt", "_get_fmode", 1}, {"crt", "__p__fmode", 0}, {"crt", "__p__commode", 0}, {"crt", "__p__adjust_fdiv", 0}, {"crt", "_errno", 0},
        {"crt","__crtGetShowWindowMode",0},{"crt","_get_show_window_mode",0},
        {"crt","_get_narrow_winmain_command_line",0},{"crt","_get_wide_winmain_command_line",0},
        {"crt","__crtSetUnhandledExceptionFilter",1},
        {"crt","__crtTerminateProcess",1},
        {"crt","_crt_debugger_hook",1},{"crt","__crt_debugger_hook",1},
        {"crt", "_configure_narrow_argv", 1}, {"crt", "_initialize_narrow_environment", 0},
        {"crt", "_get_initial_narrow_environment", 0}, {"crt", "_get_initial_wide_environment", 0}, {"crt", "_set_app_type", 1}, {"crt", "_set_new_handler", 1}, {"crt", "_query_new_handler", 0}, {"crt", "_query_new_mode", 0}, {"crt", "_callnewh", 1}, {"crt", "_set_new_mode", 1}, 
        {"crt", "__setusermatherr", 1}, {"crt", "_set_invalid_parameter_handler", 1},{"crt","_set_thread_local_invalid_parameter_handler",1},{"crt","_getpid",0},{"crt","_msize",1},
#define CRT_INTEGER(name,routine,argc,wide) {"crt",#name,argc,wide},
#include "crt_rotate_absolute_entries.inc"
#undef CRT_INTEGER
        {"crt","_byteswap_ushort",1},{"crt","_byteswap_ulong",1},{"crt","_byteswap_uint64",1},
        {"crt", "_initterm", 2}, {"crt", "_initterm_e", 2}, {"crt", "_crt_at_quick_exit", 1}, {"crt", "at_quick_exit", 1}, {"crt", "quick_exit", 1}, {"crt", "_crt_atexit", 1}, {"crt", "atexit", 1}, {"crt", "_onexit", 1},
        {"crt", "_cexit", 0}, {"crt", "exit", 1}, {"crt", "_exit", 1}, {"crt", "abort", 0}, {"crt", "_set_abort_behavior", 2},
        {"crt","raise",1},{"crt","_invalid_parameter",5},{"crt","_invalid_parameter_noinfo_noreturn",0},{"crt","_invoke_watson",5},
        {"crt", "_c_exit", 0}, {"crt", "__dllonexit", 3},
        {"crt", "_initialize_onexit_table", 1}, {"crt", "_register_onexit_function", 2}, {"crt", "_execute_onexit_table", 1},
        {"crt", "_register_thread_local_exe_atexit_callback", 1},
        {"crt", "malloc", 1}, {"crt", "calloc", 2}, {"crt", "realloc", 2}, {"crt", "_recalloc", 3}, {"crt", "free", 1},
        {"crt", "_aligned_malloc", 2}, {"crt", "_aligned_realloc", 3}, {"crt", "_aligned_free", 1}, {"crt","_aligned_offset_malloc",3}, {"crt","_aligned_offset_realloc",4}, {"crt","_aligned_recalloc",4}, {"crt","_aligned_offset_recalloc",5}, {"crt","_aligned_msize",3},
        {"kernel32.dll", "RtlMoveMemory", 3}, {"ntdll.dll", "RtlMoveMemory", 3}, {"crt", "memcpy", 3}, {"crt", "memmove", 3}, {"crt", "memset", 3}, {"crt", "memcmp", 3},
        {"crt", "strlen", 1}, {"crt", "strcmp", 2}, {"crt", "strncmp", 3}, {"crt", "strcpy", 2}, {"crt", "strncpy", 3},
        {"crt", "strcat", 2}, {"crt", "strncat", 3}, {"crt", "wcscat", 2}, {"crt", "wcsncat", 3},
        {"crt", "_get_stream_buffer_pointers", 4}, {"crt", "__acrt_iob_func", 1}, {"crt", "__iob_func", 0}, 
        {"crt", "puts", 1}, {"crt", "putchar", 1}, {"crt", "printf", 1}, {"crt", "fprintf", 2},
        {"crt", "vprintf", 2}, {"crt", "wprintf", 1}, {"crt", "vwprintf", 2}, {"crt", "fwprintf", 2}, {"crt", "vfwprintf", 3}, {"crt", "vfprintf", 3}, {"crt", "__stdio_common_vfprintf", 5,1}, {"crt", "__stdio_common_vfprintf_s", 5,1}, {"crt", "__stdio_common_vfwprintf_s", 5,1}, {"crt", "__stdio_common_vfwprintf", 5,1}, {"crt", "snprintf", 3},
        {"crt","__conio_common_vcprintf",4,1},{"crt","__conio_common_vcprintf_s",4,1},{"crt","__conio_common_vcprintf_p",4,1},
        {"crt","__conio_common_vcwprintf",4,1},{"crt","__conio_common_vcwprintf_s",4,1},{"crt","__conio_common_vcwprintf_p",4,1},
        {"crt","_cprintf",1},{"crt","_cprintf_l",2},{"crt","_cprintf_s",1},{"crt","_cprintf_s_l",2},{"crt","_cprintf_p",1},{"crt","_cprintf_p_l",2},
        {"crt","_cwprintf",1},{"crt","_cwprintf_l",2},{"crt","_cwprintf_s",1},{"crt","_cwprintf_s_l",2},{"crt","_cwprintf_p",1},{"crt","_cwprintf_p_l",2},
        {"crt","_vcprintf",2},{"crt","_vcprintf_l",3},{"crt","_vcprintf_s",2},{"crt","_vcprintf_s_l",3},{"crt","_vcprintf_p",2},{"crt","_vcprintf_p_l",3},
        {"crt","_vcwprintf",2},{"crt","_vcwprintf_l",3},{"crt","_vcwprintf_s",2},{"crt","_vcwprintf_s_l",3},{"crt","_vcwprintf_p",2},{"crt","_vcwprintf_p_l",3},
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        
        {"kernel32.dll", "IsDBCSLeadByte", 1},
        {"ntdll.dll", "LdrShutdownThread", 0}, {"ntdll.dll", "LdrShutdownProcess", 0}, {"ntdll.dll", "RtlProcessFlsData", 2, 0, 0, 0x2},
        {"kernel32.dll", "FlsAlloc", 1}, {"kernel32.dll", "FlsFree", 1}, {"kernel32.dll", "FlsGetValue", 1}, {"kernel32.dll", "FlsGetValue2", 1}, {"kernel32.dll", "FlsSetValue", 2},
        {"crt", "__p__acmdln", 0}, {"crt", "__p__wcmdln", 0}, {"crt", "strstr", 2}, {"crt", "strchr", 2}, {"crt", "strrchr", 2}, 
        
        
        
        
        
        
        
        
        
        {"crt", "__stdio_common_vsnprintf_s", 7,1}, {"crt", "__stdio_common_vsnwprintf_s", 7,1}, {"crt", "_invalid_parameter_noinfo", 0}, {"crt", "__stdio_common_vsprintf_s", 6,1}, {"crt", "__stdio_common_vsprintf", 6,1}, {"crt", "vsnprintf", 4},
        {"crt","sprintf",2},
        {"crt","vsprintf",3},
        {"crt","sprintf_s",3},
        {"crt","vsprintf_s",4},
        {"crt","swprintf_s",3},
        {"crt","vswprintf_s",4},
        {"crt","_snprintf",3},
        {"crt","_vsnprintf",4},
        {"crt","_snwprintf",3},
        {"crt","_vsnwprintf",4},
        {"crt","_snprintf_s",4},
        {"crt","_vsnprintf_s",5},
        {"crt","_snwprintf_s",4},
        {"crt","_vsnwprintf_s",5},
        {"crt","_scprintf",1},
        {"crt","_vscprintf",2},
        {"crt","_scwprintf",1},
        {"crt","_vscwprintf",2},
        {"crt","__stdio_common_vswprintf",6,1},{"crt","__stdio_common_vswprintf_s",6,1},
        {"crt","__stdio_common_vsprintf_p",6,1},{"crt","__stdio_common_vswprintf_p",6,1},{"crt","__stdio_common_vfprintf_p",5,1},{"crt","__stdio_common_vfwprintf_p",5,1},
        {"crt", "signal", 2}, {"crt", "__getmainargs", 5}, {"crt", "__wgetmainargs", 5},
        {"crtdll.dll","__GetMainArgs",4,0,0,0,true},
        {"msvcrt20.dll","__getmainargs",5,0,0,0,true},{"msvcrt20.dll","__wgetmainargs",5,0,0,0,true},
        {"msvcrtd.dll","__getmainargs",5,0,0,0,true},{"msvcrtd.dll","__wgetmainargs",5,0,0,0,true},
        
        
        
        
        {"crt", "__p___wargv", 0}, {"crt", "__p__wenviron", 0},
        {"crt", "__p___initenv", 0}, {"crt", "__p___winitenv", 0},
        {"crt", "_initialize_wide_environment", 0}, {"crt", "_configure_wide_argv", 1}, 
    };
    static const auto catalog = [&] {
        startup_profile::Scope phase("services","descriptor_table",true);
        struct Entry {std::span<const WindowsServiceDescriptor> descriptors;bool unique;std::string_view name;RuntimeHandler handler;};
        const auto legacy_output=legacy_output_descriptors(table);
        const auto msvc=build_msvc_service_descriptors();
        const Entry entries[]{
            {table, false, "runtime_base", nullptr},
            {crt_exit_exports::descriptors(),true,"legacy_crt_exit",&WindowsServices::invoke_legacy_crt_exit},
            {crt_format_variant_descriptors(), false, "crt_format_variant_descriptors", nullptr},
            {legacy_output, true, "legacy_crt_output_format", nullptr},
            {crt_io_service_descriptors(), true, "crt_io_service_descriptors", &WindowsServices::invoke_crt_io},
            {exception_service_descriptors(), true, "exception_service_descriptors", &WindowsServices::invoke_exception},
            {gui_core_service_descriptors(), true, "gui_core_service_descriptors", &WindowsServices::invoke_gui},
            {network_config_service_descriptors(), true, "network_config_service_descriptors", &WindowsServices::invoke_network_config},
            {property_page_service_descriptors(), true, "property_page_service_descriptors", &WindowsServices::invoke_property_page},
            {compatibility_service_descriptors(), true, "compatibility_service_descriptors", &WindowsServices::invoke_compatibility},
            {crt_character_service_descriptors(), true, "crt_character_service_descriptors", &WindowsServices::invoke_compatibility},
            {gui_service_descriptors(), true, "gui_service_descriptors", &WindowsServices::invoke_gui_support},
            {gdi_service_descriptors(), true, "gdi_service_descriptors", &WindowsServices::invoke_gdi},
            {input_service_descriptors(), true, "input_service_descriptors", &WindowsServices::invoke_input_api},
            {raw_input_service_descriptors(), true, "raw_input_service_descriptors", &WindowsServices::invoke_raw_input},
            {pointer_service_descriptors(), true, "pointer_service_descriptors", &WindowsServices::invoke_pointer_input},
            {hid_service_descriptors(), true, "hid_service_descriptors", &WindowsServices::invoke_hid},
            {icon_service_descriptors(), true, "icon_service_descriptors", &WindowsServices::invoke_icon_api},
            {dib_transfer_service_descriptors(), true, "dib_transfer_service_descriptors", &WindowsServices::invoke_dib_transfer},
            {gdiplus_service_descriptors(), true, "gdiplus_service_descriptors", &WindowsServices::invoke_gdiplus},
            {task_dialog_service_descriptors(), true, "task_dialog_service_descriptors", &WindowsServices::invoke_task_dialog},
            {opencl_service_descriptors(), true, "opencl_service_descriptors", &WindowsServices::invoke_opencl},
            {vulkan_service_descriptors(), true, "vulkan_service_descriptors", &WindowsServices::invoke_vulkan},
            {directml_export_service_descriptors(), true, "directml_export_service_descriptors", &WindowsServices::invoke_directml},
            {directml_object_service_descriptors(), false, "directml_object_service_descriptors", &WindowsServices::invoke_directml},
            {xess_service_descriptors(), true, "xess_service_descriptors", &WindowsServices::invoke_xess},
            {fidelityfx_service_descriptors(), true, "fidelityfx_service_descriptors", &WindowsServices::invoke_fidelityfx},
            {gaming_tcui_service_descriptors(), true, "gaming_tcui_service_descriptors", &WindowsServices::invoke_gaming_tcui},
            {msvcp_pmr_service_descriptors(), true, "msvcp_pmr_service_descriptors", &WindowsServices::invoke_msvcp_pmr},
            {msvcp_values_service_descriptors(), true, "msvcp_values_service_descriptors", &WindowsServices::invoke_msvcp_values},
            {console_screen_service_descriptors(), true, "console_screen_service_descriptors", &WindowsServices::invoke_console_screen},
            {user32_legacy_service_descriptors(), true, "user32_legacy_service_descriptors", &WindowsServices::invoke_user32_legacy},
            {msvcp_special_math_service_descriptors(), true, "msvcp_special_math_service_descriptors", &WindowsServices::invoke_msvcp_special_math},
            {webview2_loader_service_descriptors(), true, "webview2_loader_service_descriptors", &WindowsServices::invoke_webview2},
            {webview2_object_service_descriptors(), false, "webview2_object_service_descriptors", &WindowsServices::invoke_webview2},
            {webbrowser_service_descriptors(), false, "webbrowser_service_descriptors", &WindowsServices::invoke_webbrowser},
            {d3d12_export_service_descriptors(), true, "d3d12_export_service_descriptors", &WindowsServices::invoke_d3d12},
            {d3d12_object_service_descriptors(), false, "d3d12_object_service_descriptors", &WindowsServices::invoke_d3d12},
            {dxcore_export_service_descriptors(), true, "dxcore_export_service_descriptors", &WindowsServices::invoke_dxcore},
            {dxcore_object_service_descriptors(), false, "dxcore_object_service_descriptors", &WindowsServices::invoke_dxcore},
            {common_dialog_service_descriptors(), true, "common_dialog_service_descriptors", &WindowsServices::invoke_common_dialog},
            {menu_service_descriptors(), true, "menu_service_descriptors", &WindowsServices::invoke_menu},
            {shell_service_descriptors(), true, "shell_service_descriptors", &WindowsServices::invoke_shell},
            {ole_service_descriptors(), true, "ole_service_descriptors", &WindowsServices::invoke_ole},
            {ole_stream_service_descriptors(), true, "ole_stream_service_descriptors", &WindowsServices::invoke_ole_stream},
            {storage_service_descriptors(), true, "storage_service_descriptors", &WindowsServices::invoke_storage},
            {msi_service_descriptors(), true, "msi_service_descriptors", &WindowsServices::invoke_msi},
            {esent_service_descriptors(), true, "esent_service_descriptors", &WindowsServices::invoke_esent},
            {safearray_service_descriptors(), true, "safearray_service_descriptors", &WindowsServices::invoke_safearray},
            {resource_service_descriptors(), true, "resource_service_descriptors", &WindowsServices::invoke_resource},
            {security_service_descriptors(), true, "security_service_descriptors", &WindowsServices::invoke_security},
            {msvc, true, "msvc_service_descriptors", &WindowsServices::invoke_msvc},
            {control_service_descriptors(), true, "control_service_descriptors", &WindowsServices::invoke_control_api},
            {userstring_service_descriptors(), true, "userstring_service_descriptors", &WindowsServices::invoke_userstring},
            {msxml_service_descriptors(), false, "msxml_service_descriptors", &WindowsServices::invoke_msxml},
            {ribbon_service_descriptors(), false, "ribbon_service_descriptors", &WindowsServices::invoke_ribbon},
            {virtual_desktop_service_descriptors(), false, "virtual_desktop_service_descriptors", &WindowsServices::invoke_virtual_desktop},
            {wmi_service_descriptors(), false, "wmi_service_descriptors", &WindowsServices::invoke_wmi},
            {smart_card_service_descriptors(), true, "smart_card_service_descriptors", &WindowsServices::invoke_smart_card},
            {native_library_service_descriptors(), false, "native_library_service_descriptors", &WindowsServices::invoke_native_library},
            {dbghelp_service_descriptors(), false, "dbghelp_service_descriptors", &WindowsServices::invoke_dbghelp},
            {script_service_descriptors(), false, "script_service_descriptors", &WindowsServices::invoke_script},
            {metafile_service_descriptors(), false, "metafile_service_descriptors", &WindowsServices::invoke_metafile},
            {eventlog_service_descriptors(), false, "eventlog_service_descriptors", &WindowsServices::invoke_eventlog},
            {http_service_descriptors(), false, "http_service_descriptors", &WindowsServices::invoke_http},
            {fiber_service_descriptors(), false, "fiber_service_descriptors", &WindowsServices::invoke_fiber},
            {printing_service_descriptors(), false, "printing_service_descriptors", &WindowsServices::invoke_printing},
            {print_dialog_service_descriptors(), false, "print_dialog_service_descriptors", &WindowsServices::invoke_print_dialog},
            {gdi_path_service_descriptors(), false, "gdi_path_service_descriptors", &WindowsServices::invoke_gdi_path},
            {gdi_state_service_descriptors(), false, "gdi_state_service_descriptors", &WindowsServices::invoke_gdi_state},
            {accessible_service_descriptors(), false, "accessible_service_descriptors", &WindowsServices::invoke_accessible},
            {dwrite_service_descriptors(), false, "dwrite_service_descriptors", &WindowsServices::invoke_dwrite},
            {registered_wait_service_descriptors(), false, "registered_wait_service_descriptors", &WindowsServices::invoke_registered_wait},
            {math_service_descriptors(), false, "math_service_descriptors", &WindowsServices::invoke_math},
            {crt_string_service_descriptors(), false, "crt_string_service_descriptors", &WindowsServices::invoke_crt_string},
            {path_service_descriptors(), false, "path_service_descriptors", &WindowsServices::invoke_path},
            {time_service_descriptors(), false, "time_service_descriptors", &WindowsServices::invoke_time},
            {mapping_service_descriptors(), false, "mapping_service_descriptors", &WindowsServices::invoke_mapping},
            {process_service_descriptors(), false, "process_service_descriptors", &WindowsServices::invoke_process},
            {nt_process_service_descriptors(), false, "nt_process_service_descriptors", &WindowsServices::invoke_nt_process},
            {nt_native_service_descriptors(), false, "nt_native_service_descriptors", &WindowsServices::invoke_nt_native},
            {winrt_service_descriptors(), false, "winrt_service_descriptors", &WindowsServices::invoke_winrt},
            {com_marshal_service_descriptors(), false, "com_marshal_service_descriptors", &WindowsServices::invoke_com_marshal},
            {com_context_service_descriptors(), false, "com_context_service_descriptors", &WindowsServices::invoke_com_context},
            {com_error_service_descriptors(), false, "com_error_service_descriptors", &WindowsServices::invoke_com_error},
            {type_library_service_descriptors(), false, "type_library_service_descriptors", &WindowsServices::invoke_type_library},
            {winrt_error_service_descriptors(), false, "winrt_error_service_descriptors", &WindowsServices::invoke_winrt_error},
            {ntdll_misc_service_descriptors(), false, "ntdll_misc_service_descriptors", &WindowsServices::invoke_ntdll_misc},
            {ntdll_pure_service_descriptors(), false, "ntdll_pure_service_descriptors", &WindowsServices::invoke_ntdll_pure},
            {kernel32_extra_service_descriptors(), false, "kernel32_extra_service_descriptors", &WindowsServices::invoke_kernel32_extra},
            {advapi32_extra_service_descriptors(), false, "advapi32_extra_service_descriptors", &WindowsServices::invoke_advapi32_extra},
            {user32_extra_service_descriptors(), false, "user32_extra_service_descriptors", &WindowsServices::invoke_user32_extra},
            {gdi32_extra_service_descriptors(), false, "gdi32_extra_service_descriptors", &WindowsServices::invoke_gdi32_extra},
            {oleaut32_conversion_service_descriptors(), false, "oleaut32_conversion_service_descriptors", &WindowsServices::invoke_oleaut32_conversion},
            {oleaut32_dispatch_service_descriptors(), false, "oleaut32_dispatch_service_descriptors", &WindowsServices::invoke_oleaut32_dispatch},
            {crt_extra_service_descriptors(), false, "crt_extra_service_descriptors", &WindowsServices::invoke_crt_extra},
            {crt_console_read_service_descriptors(), false, "crt_console_read_service_descriptors", &WindowsServices::invoke_crt_console_read},
            {com_moniker_service_descriptors(), true, "com_moniker_service_descriptors", &WindowsServices::invoke_com_monikers},
            {hlink_service_descriptors(), true, "hlink_service_descriptors", &WindowsServices::invoke_hlink},
            {directshow_service_descriptors(), true, "directshow_service_descriptors", &WindowsServices::invoke_directshow},
            {ole_advise_service_descriptors(), true, "ole_advise_service_descriptors", &WindowsServices::invoke_ole_advise},
            {crt_mbcs_service_descriptors(), false, "crt_mbcs_service_descriptors", &WindowsServices::invoke_crt_mbcs},
            {crt_runtime_extra_service_descriptors(), false, "crt_runtime_extra_service_descriptors", &WindowsServices::invoke_crt_runtime_extra},
            {shlwapi_string_service_descriptors(), false, "shlwapi_string_service_descriptors", &WindowsServices::invoke_shlwapi_string},
            {shlwapi_misc_service_descriptors(), false, "shlwapi_misc_service_descriptors", &WindowsServices::invoke_shlwapi_misc},
            {shell_path_service_descriptors(), false, "shell_path_service_descriptors", &WindowsServices::invoke_shell_paths},
            {shell_utility_service_descriptors(), true, "shell_utility_service_descriptors", &WindowsServices::invoke_shell_utilities},
            {url_download_service_descriptors(), true, "url_download_service_descriptors", &WindowsServices::invoke_url_download},
            {ole_wrapper_service_descriptors(), true, "ole_wrapper_service_descriptors", &WindowsServices::invoke_ole_wrappers},
            {file_link_service_descriptors(), true, "file_link_service_descriptors", &WindowsServices::invoke_file_links},
            {power_scheme_service_descriptors(), true, "power_scheme_service_descriptors", &WindowsServices::invoke_power_schemes},
            {ole_picture_service_descriptors(), true, "ole_picture_service_descriptors", &WindowsServices::invoke_ole_picture},
            {dxdiag_service_descriptors(), true, "dxdiag_service_descriptors", &WindowsServices::invoke_dxdiag},
            {shell_icon_service_descriptors(), false, "shell_icon_service_descriptors", &WindowsServices::invoke_shell_icons},
            {ole_misc_service_descriptors(), false, "ole_misc_service_descriptors", &WindowsServices::invoke_ole_misc},
            {ntdll_table_service_descriptors(), false, "ntdll_table_service_descriptors", &WindowsServices::invoke_ntdll_tables},
            {ntdll_tree_service_descriptors(), true, "ntdll_tree_service_descriptors", &WindowsServices::invoke_ntdll_trees},
            {ntdll_registry_service_descriptors(), true, "ntdll_registry_service_descriptors", &WindowsServices::invoke_ntdll_registry},
            {xstate_context_service_descriptors(), true, "xstate_context_service_descriptors", &WindowsServices::invoke_xstate_context},
            {ntdll_sync_service_descriptors(), true, "ntdll_sync_service_descriptors", &WindowsServices::invoke_ntdll_sync},
            {keyed_event_service_descriptors(), true, "keyed_event_service_descriptors", &WindowsServices::invoke_keyed_event},
            {comctl_array_service_descriptors(), true, "comctl_array_service_descriptors", &WindowsServices::invoke_comctl_arrays},
            {comctl_misc_service_descriptors(), true, "comctl_misc_service_descriptors", &WindowsServices::invoke_comctl_misc},
            {ntdll_extras_service_descriptors(), true, "ntdll_extras_service_descriptors", &WindowsServices::invoke_ntdll_extras},
            {kernel32_legacy_service_descriptors(), true, "kernel32_legacy_service_descriptors", &WindowsServices::invoke_kernel32_legacy},
            {ole_user_marshal_service_descriptors(), true, "ole_user_marshal_service_descriptors", &WindowsServices::invoke_ole_user_marshal},
            {kernelbase_extra_service_descriptors(), true, "kernelbase_extra_service_descriptors", &WindowsServices::invoke_kernelbase_extras},
            {geo_service_descriptors(), true, "geo_service_descriptors", &WindowsServices::invoke_geo},
            {installable_driver_service_descriptors(), true, "installable_driver_service_descriptors", &WindowsServices::invoke_installable_driver},
            {http_helper_service_descriptors(), true, "http_helper_service_descriptors", &WindowsServices::invoke_http_helpers},
            {glu_service_descriptors(), true, "glu_service_descriptors", &WindowsServices::invoke_glu},
            {wts_service_descriptors(), true, "wts_service_descriptors", &WindowsServices::invoke_wts},
            {setup_inf_service_descriptors(), true, "setup_inf_service_descriptors", &WindowsServices::invoke_setup_inf},
            {netapi_service_descriptors(), true, "netapi_service_descriptors", &WindowsServices::invoke_netapi},
            {iphelper_extra_service_descriptors(), true, "iphelper_extra_service_descriptors", &WindowsServices::invoke_iphelper_extras},
            {user32_window_extra_service_descriptors(), true, "user32_window_extra_service_descriptors", &WindowsServices::invoke_user32_window_extras},
            {path_extra_service_descriptors(), false, "path_extra_service_descriptors", &WindowsServices::invoke_path_extra},
            {url_service_descriptors(), false, "url_service_descriptors", &WindowsServices::invoke_url},
            {rpc_client_service_descriptors(), false, "rpc_client_service_descriptors", &WindowsServices::invoke_rpc_client},
            {desktop_notification_service_descriptors(), false, "desktop_notification_service_descriptors", &WindowsServices::invoke_desktop_notification},
            {gui_drag_service_descriptors(), false, "gui_drag_service_descriptors", &WindowsServices::invoke_gui_drag},
            {gui_move_size_service_descriptors(), false, "gui_move_size_service_descriptors", &WindowsServices::invoke_gui_move_size},
            {ole_drag_service_descriptors(), false, "ole_drag_service_descriptors", &WindowsServices::invoke_ole_drag},
            {gui_rpc_service_descriptors(), false, "gui_rpc_service_descriptors", &WindowsServices::invoke_gui_rpc},
            {com_proxy_service_descriptors(), false, "com_proxy_service_descriptors", &WindowsServices::invoke_com_proxy},
            {power_notification_service_descriptors(), false, "power_notification_service_descriptors", &WindowsServices::invoke_power_notification},
            {data_protection_service_descriptors(), false, "data_protection_service_descriptors", &WindowsServices::invoke_data_protection},
            {application_policy_service_descriptors(), false, "application_policy_service_descriptors", &WindowsServices::invoke_application_policy},
            {opengl_service_descriptors(), false, "opengl_service_descriptors", &WindowsServices::invoke_opengl},
            {angle_service_descriptors(), false, "angle_service_descriptors", &WindowsServices::invoke_angle},
            {graphics_compat_service_descriptors(), false, "graphics_compat_service_descriptors", &WindowsServices::invoke_graphics_compat},
            {legacy_gdi_service_descriptors(), false, "legacy_gdi_service_descriptors", &WindowsServices::invoke_legacy_gdi},
            {legacy_user_service_descriptors(), false, "legacy_user_service_descriptors", &WindowsServices::invoke_legacy_user},
            {kernel_driver_service_descriptors(), false, "kernel_driver_service_descriptors", &WindowsServices::invoke_kernel_api},
            {hook_service_descriptors(), false, "hook_service_descriptors", &WindowsServices::invoke_hooks},
            {activation_service_descriptors(), false, "activation_service_descriptors", &WindowsServices::invoke_activation},
            {theme_service_descriptors(), false, "theme_service_descriptors", &WindowsServices::invoke_theme},
            {property_service_descriptors(), false, "property_service_descriptors", &WindowsServices::invoke_properties},
            {profile_service_descriptors(), false, "profile_service_descriptors", &WindowsServices::invoke_profile},
            {legacy_device_service_descriptors(), false, "legacy_device_service_descriptors", &WindowsServices::invoke_legacy_device},
            {avifil32_service_descriptors(), false, "avifil32_service_descriptors", &WindowsServices::invoke_avifil32},
            {vtable_proxy_service_descriptors(), false, "vtable_proxy_service_descriptors", &WindowsServices::invoke_vtable_proxy},
            {shell_idlist_service_descriptors(), false, "shell_idlist_service_descriptors", &WindowsServices::invoke_shell_idlist},
            {winstation_service_descriptors(), false, "winstation_service_descriptors", &WindowsServices::invoke_winstation},
            {version_service_descriptors(), false, "version_service_descriptors", &WindowsServices::invoke_version},
            {locale_service_descriptors(), false, "locale_service_descriptors", &WindowsServices::invoke_locale},
            {font_service_descriptors(), false, "font_service_descriptors", &WindowsServices::invoke_fonts},
            {crypto_service_descriptors(), false, "crypto_service_descriptors", &WindowsServices::invoke_crypto},
            {certificate_service_descriptors(), false, "certificate_service_descriptors", &WindowsServices::invoke_certificate},
            {network_service_descriptors(), false, "network_service_descriptors", &WindowsServices::invoke_network},
            {mpr_service_descriptors(), false, "mpr_service_descriptors", &WindowsServices::invoke_mpr},
            {environment_service_descriptors(), true, "environment_service_descriptors", &WindowsServices::invoke_environment},
            {thread_service_descriptors(), true, "thread_service_descriptors", &WindowsServices::invoke_thread},
            {file_service_descriptors(), false, "file_service_descriptors", &WindowsServices::invoke_file},
            {file_encryption_service_descriptors(), false, "file_encryption_service_descriptors", &WindowsServices::invoke_file_encryption},
            {serial_service_descriptors(), false, "serial_service_descriptors", &WindowsServices::invoke_serial},
            {console_service_descriptors(), false, "console_service_descriptors", &WindowsServices::invoke_console_control},
            {volume_service_descriptors(), false, "volume_service_descriptors", &WindowsServices::invoke_volume},
            {error_service_descriptors(), false, "error_service_descriptors", &WindowsServices::invoke_error},
            {tls_service_descriptors(), false, "tls_service_descriptors", &WindowsServices::invoke_tls},
            {registry_service_descriptors(), false, "registry_service_descriptors", &WindowsServices::invoke_registry},
            {d3d9_service_descriptors(), false, "d3d9_service_descriptors", &WindowsServices::invoke_d3d9},
            {d3d11_service_descriptors(), false, "d3d11_service_descriptors", &WindowsServices::invoke_d3d11},
            {dsound_service_descriptors(), false, "dsound_service_descriptors", &WindowsServices::invoke_dsound},
            {xaudio_service_descriptors(), false, "xaudio_service_descriptors", &WindowsServices::invoke_xaudio},
            {wasapi_service_descriptors(), false, "wasapi_service_descriptors", &WindowsServices::invoke_wasapi},
            {wic_service_descriptors(), false, "wic_service_descriptors", &WindowsServices::invoke_wic},
            {media_foundation_service_descriptors(), false, "media_foundation_service_descriptors", &WindowsServices::invoke_media_foundation},
            {dinput_service_descriptors(), false, "dinput_service_descriptors", &WindowsServices::invoke_dinput},
            {directmusic_service_descriptors(), false, "directmusic_service_descriptors", &WindowsServices::invoke_directmusic},
            {memory_service_descriptors(), true, "memory_service_descriptors", &WindowsServices::invoke_memory},
            {service_control_descriptors(), false, "service_control_descriptors", &WindowsServices::invoke_service_control},
            {shell_memory_stream_descriptors(), false, "shell_memory_stream_descriptors", &WindowsServices::invoke_ole_stream},
            {shell_item_service_descriptors(), false, "shell_item_service_descriptors", &WindowsServices::invoke_shell_item},
            {lsa_service_descriptors(), false, "lsa_service_descriptors", &WindowsServices::invoke_lsa},
            {property_key_service_descriptors(), false, "property_key_service_descriptors", &WindowsServices::invoke_property_keys},
            {printing_escape_service_descriptors(), false, "printing_escape_service_descriptors", &WindowsServices::invoke_printing},
            {imm_service_descriptors(), false, "imm_service_descriptors", &WindowsServices::invoke_imm},
            {imm_system_service_descriptors(), false, "imm_system_service_descriptors", &WindowsServices::invoke_imm_system},
            {shell_notification_service_descriptors(), false, "shell_notification_service_descriptors", &WindowsServices::invoke_shell_notification},
            {certificate_decode_service_descriptors(), false, "certificate_decode_service_descriptors", &WindowsServices::invoke_certificate_decode},
            {certificate_key_service_descriptors(), false, "certificate_key_service_descriptors", &WindowsServices::invoke_certificate_key},
            {certificate_find_service_descriptors(), false, "certificate_find_service_descriptors", &WindowsServices::invoke_certificate_find},
            {dpapi_service_descriptors(), false, "dpapi_service_descriptors", &WindowsServices::invoke_dpapi},
            {credential_service_descriptors(), false, "credential_service_descriptors", &WindowsServices::invoke_credentials},
            {dbghelp_symbol_service_descriptors(), false, "dbghelp_symbol_service_descriptors", &WindowsServices::invoke_dbghelp},
            {minidump_service_descriptors(), false, "minidump_service_descriptors", &WindowsServices::invoke_dbghelp},
            {heap_service_descriptors(), false, "heap_service_descriptors", &WindowsServices::invoke_heap},
            {working_set_service_descriptors(), false, "working_set_service_descriptors", &WindowsServices::invoke_memory},
            {anonymous_token_service_descriptors(), false, "anonymous_token_service_descriptors", &WindowsServices::invoke_security},
            {private_security_service_descriptors(), true, "private_security_service_descriptors", &WindowsServices::invoke_private_security},
            {msvcp_runtime_service_descriptors(), true, "msvcp_runtime_service_descriptors", &WindowsServices::invoke_msvcp_runtime},
            {d3dkmt_sync_service_descriptors(), true, "d3dkmt_sync_service_descriptors", &WindowsServices::invoke_d3dkmt_sync},
            {d3dkmt_resource_service_descriptors(), true, "d3dkmt_resource_service_descriptors", &WindowsServices::invoke_d3dkmt_resource},
            {gdi_misc_service_descriptors(), true, "gdi_misc_service_descriptors", &WindowsServices::invoke_gdi_misc},
            {windows_metafile_service_descriptors(), true, "windows_metafile_service_descriptors", &WindowsServices::invoke_windows_metafile},
            {mask_blit_service_descriptors(), true, "mask_blit_service_descriptors", &WindowsServices::invoke_mask_blit},
            {icm_service_descriptors(), true, "icm_service_descriptors", &WindowsServices::invoke_icm},
            {mscms_service_descriptors(), true, "mscms_service_descriptors", &WindowsServices::invoke_mscms},
            {mscms_transform_service_descriptors(), true, "mscms_transform_service_descriptors", &WindowsServices::invoke_mscms_transform},
            {etw_service_descriptors(), false, "etw_service_descriptors", &WindowsServices::invoke_etw},
            {perflib_service_descriptors(), false, "perflib_service_descriptors", &WindowsServices::invoke_perflib},
            {pdh_service_descriptors(), true, "pdh_service_descriptors", &WindowsServices::invoke_pdh},
            {transaction_service_descriptors(), true, "transaction_service_descriptors", &WindowsServices::invoke_transactions},
            {system_object_service_descriptors(), true, "system_object_service_descriptors", &WindowsServices::invoke_system_objects},
            {dde_service_descriptors(), true, "dde_service_descriptors", &WindowsServices::invoke_dde},
            {user_session_service_descriptors(), true, "user_session_service_descriptors", &WindowsServices::invoke_user_session},
            {com_spy_service_descriptors(), true, "com_spy_service_descriptors", &WindowsServices::invoke_com_spy},
            {url_security_service_descriptors(), true, "url_security_service_descriptors", &WindowsServices::invoke_url_security},
            {dxva2_service_descriptors(), true, "dxva2_service_descriptors", &WindowsServices::invoke_dxva2},
            {network_diagnostic_service_descriptors(), true, "network_diagnostic_service_descriptors", &WindowsServices::invoke_network_diagnostics},
            {credential_ui_service_descriptors(), true, "credential_ui_service_descriptors", &WindowsServices::invoke_credential_ui},
            {certificate_ui_service_descriptors(), true, "certificate_ui_service_descriptors", &WindowsServices::invoke_certificate_ui},
            {winusb_service_descriptors(), true, "winusb_service_descriptors", &WindowsServices::invoke_winusb},
            {icu_character_service_descriptors(), true, "icu_character_service_descriptors", &WindowsServices::invoke_icu_character},
            {icu_set_service_descriptors(), true, "icu_set_service_descriptors", &WindowsServices::invoke_icu_set},
            {icu_trie_service_descriptors(), true, "icu_trie_service_descriptors", &WindowsServices::invoke_icu_trie},
            {icu_string_service_descriptors(), true, "icu_string_service_descriptors", &WindowsServices::invoke_icu_guest_text},
            {icu_text_service_descriptors(), true, "icu_text_service_descriptors", &WindowsServices::invoke_icu_guest_text},
            {icu_break_service_descriptors(), true, "icu_break_service_descriptors", &WindowsServices::invoke_icu_break},
            {icu_case_service_descriptors(), true, "icu_case_service_descriptors", &WindowsServices::invoke_icu_case},
            {icu_normalization_service_descriptors(), true, "icu_normalization_service_descriptors", &WindowsServices::invoke_icu_normalization},
            {icu_enumeration_service_descriptors(), true, "icu_enumeration_service_descriptors", &WindowsServices::invoke_icu_guest_text},
            {icu_locale_service_descriptors(), true, "icu_locale_service_descriptors", &WindowsServices::invoke_icu_locale},
            {icu_currency_service_descriptors(), true, "icu_currency_service_descriptors", &WindowsServices::invoke_icu_currency},
            {icu_calendar_service_descriptors(), true, "icu_calendar_service_descriptors", &WindowsServices::invoke_icu_calendar},
            {icu_date_pattern_service_descriptors(), true, "icu_date_pattern_service_descriptors", &WindowsServices::invoke_icu_date_pattern},
            {icu_number_service_descriptors(), true, "icu_number_service_descriptors", &WindowsServices::invoke_icu_number},
            {icu_date_format_service_descriptors(), true, "icu_date_format_service_descriptors", &WindowsServices::invoke_icu_date_format},
            {icu_formatted_service_descriptors(), true, "icu_formatted_service_descriptors", &WindowsServices::invoke_icu_formatted},
            {icu_collation_service_descriptors(), true, "icu_collation_service_descriptors", &WindowsServices::invoke_icu_collation},
            {icu_bidi_service_descriptors(), true, "icu_bidi_service_descriptors", &WindowsServices::invoke_icu_guest_text},
            {icu_modern_number_service_descriptors(), true, "icu_modern_number_service_descriptors", &WindowsServices::invoke_icu_modern_number},
            {icu_charset_detection_service_descriptors(), true, "icu_charset_detection_service_descriptors", &WindowsServices::invoke_icu_charset_detection},
            {icu_region_service_descriptors(), true, "icu_region_service_descriptors", &WindowsServices::invoke_icu_region},
            {icu_idna_service_descriptors(), true, "icu_idna_service_descriptors", &WindowsServices::invoke_icu_idna},
            {icu_time_scale_service_descriptors(), true, "icu_time_scale_service_descriptors", &WindowsServices::invoke_icu_time_scale},
            {icu_numbering_system_service_descriptors(), true, "icu_numbering_system_service_descriptors", &WindowsServices::invoke_icu_numbering_system},
            {icu_gender_service_descriptors(), true, "icu_gender_service_descriptors", &WindowsServices::invoke_icu_gender},
            {icu_display_names_service_descriptors(), true, "icu_display_names_service_descriptors", &WindowsServices::invoke_icu_display_names},
            {icu_resources_service_descriptors(), true, "icu_resources_service_descriptors", &WindowsServices::invoke_icu_resources},
            {icu_converter_selector_service_descriptors(), true, "icu_converter_selector_service_descriptors", &WindowsServices::invoke_icu_converter_selector},
            {icu_spoof_service_descriptors(), true, "icu_spoof_service_descriptors", &WindowsServices::invoke_icu_spoof},
            {icu_regex_service_descriptors(), true, "icu_regex_service_descriptors", &WindowsServices::invoke_icu_regex},
            {icu_message_service_descriptors(), true, "icu_message_service_descriptors", &WindowsServices::invoke_icu_message},
            {wlan_service_descriptors(), true, "wlan_service_descriptors", &WindowsServices::invoke_wlan},
            {winsnmp_service_descriptors(), true, "winsnmp_service_descriptors", &WindowsServices::invoke_winsnmp},
            {wmvcore_service_descriptors(), true, "wmvcore_service_descriptors", &WindowsServices::invoke_wmvcore},
            {cryptxml_service_descriptors(), true, "cryptxml_service_descriptors", &WindowsServices::invoke_cryptxml},
            {wsdapi_service_descriptors(), true, "wsdapi_service_descriptors", &WindowsServices::invoke_wsdapi},
            {wsd_discovery_service_descriptors(), true, "wsd_discovery_service_descriptors", &WindowsServices::invoke_wsd_discovery},
            {npptools_service_descriptors(), true, "npptools_service_descriptors", &WindowsServices::invoke_npptools},
            {webservices_service_descriptors(), true, "webservices_service_descriptors", &WindowsServices::invoke_webservices},
            {msdrm_service_descriptors(), true, "msdrm_service_descriptors", &WindowsServices::invoke_msdrm},
            {pstore_service_descriptors(), true, "pstore_service_descriptors", &WindowsServices::invoke_pstore},
            {mshtml_service_descriptors(), true, "mshtml_service_descriptors", &WindowsServices::invoke_mshtml},
            {aclui_service_descriptors(), true, "aclui_service_descriptors", &WindowsServices::invoke_aclui},
            {textserv_service_descriptors(), true, "textserv_service_descriptors", &WindowsServices::invoke_textserv},
            {dpnaddr_service_descriptors(), true, "dpnaddr_service_descriptors", &WindowsServices::invoke_dpnaddr},
            {property_system_service_descriptors(), true, "property_system_service_descriptors", &WindowsServices::invoke_property_system},
            {dsuiext_service_descriptors(), true, "dsuiext_service_descriptors", &WindowsServices::invoke_dsuiext},
            {dpnathelp_service_descriptors(), true, "dpnathelp_service_descriptors", &WindowsServices::invoke_dpnathelp},
            {dplay_service_descriptors(), true, "dplay_service_descriptors", &WindowsServices::invoke_dplay},
            {dpnet_service_descriptors(), true, "dpnet_service_descriptors", &WindowsServices::invoke_dpnet},
            {d3dlink_service_descriptors(), true, "d3dlink_service_descriptors", &WindowsServices::invoke_d3dlink},
            {d3drm_service_descriptors(), true, "d3drm_service_descriptors", &WindowsServices::invoke_d3drm},
            {xpsprint_service_descriptors(), true, "xpsprint_service_descriptors", &WindowsServices::invoke_xpsprint},
            {mfplay_service_descriptors(), true, "mfplay_service_descriptors", &WindowsServices::invoke_mfplay},
            {comsvcs_service_descriptors(), true, "comsvcs_service_descriptors", &WindowsServices::invoke_comsvcs},
            {sti_service_descriptors(), true, "sti_service_descriptors", &WindowsServices::invoke_sti},
            {sxs_service_descriptors(), true, "sxs_service_descriptors", &WindowsServices::invoke_sxs},
            {msctf_service_descriptors(), true, "msctf_service_descriptors", &WindowsServices::invoke_msctf},
            {avicap_service_descriptors(), true, "avicap_service_descriptors", &WindowsServices::invoke_avicap},
            {shell_library_service_descriptors(), true, "shell_library_service_descriptors", &WindowsServices::invoke_shell_library},
            {font_package_service_descriptors(), true, "font_package_service_descriptors", &WindowsServices::invoke_font_package},
            {mci_service_descriptors(), false, "mci_service_descriptors", &WindowsServices::invoke_mci},
        };
        RuntimeCatalog result;std::vector<detail::ServiceDescriptorGroup> groups;
        groups.reserve(std::size(entries));result.group_handlers.reserve(std::size(entries));
        for(const auto& entry:entries){groups.push_back({entry.descriptors,entry.unique,entry.name});result.group_handlers.push_back(entry.handler);}
        result.table=detail::combine_service_descriptors(groups,&result.audit,&result.names);
        result.routes=result.audit.origin;
        result.format.resize(result.table.size());
        for(std::size_t index=0;index<result.table.size();++index)result.format[index]=!result.route(index) && crt_format_symbol(result.table[index].symbol);
        // 診斷覆寫：X64ARM_RESIDENT_COMPUTE_SERVICES=0 時，純時鐘查詢改走通用相容入口的對照實作。
        const auto* clock_setting=std::getenv("X64ARM_RESIDENT_COMPUTE_SERVICES");
        if(clock_setting && std::string_view(clock_setting)=="0"){
            const auto compatible=static_cast<std::uint16_t>(result.group_handlers.size());
            result.group_handlers.push_back(&WindowsServices::invoke_compatibility); // 覆寫專用，不屬於任何登錄群組。
            for(std::size_t index=0;index<result.table.size();++index){
                const auto& item=result.table[index];
                if(item.family=="kernel32.dll" && (item.symbol=="QueryPerformanceCounter" || item.symbol=="QueryPerformanceFrequency" ||
                   item.symbol=="GetSystemTimeAsFileTime" || item.symbol=="GetTickCount"))result.routes[index]=compatible;
            }
        }
        return result;
    }();
    return catalog;
}
std::size_t ansi_length(const GuestMemory& memory,std::uint64_t pointer,std::size_t limit) {
    for(std::size_t i=0;i<=limit;){
        if(i>UINT64_MAX-pointer)throw MemoryFault(GuestAddress{pointer},Access::Read,i,"字串地址溢位");
        const auto bytes=memory.readable_prefix(GuestAddress{pointer+i},std::min<std::size_t>(limit-i,4095)+1);
        const auto* end=static_cast<const std::uint8_t*>(std::memchr(bytes.data(),0,bytes.size()));
        if(end)return i+static_cast<std::size_t>(end-bytes.data());
        if(bytes.size()>limit-i)throw HostCallFault("字串超過服務上限");
        i+=bytes.size();
    }
    throw HostCallFault("無效字串");
}
int compare_ansi(const GuestMemory& memory,std::uint64_t left,std::uint64_t right,std::size_t count) {
    for(std::size_t i=0;i<count;){
        std::span<const std::uint8_t> a,b;
        try{a=memory.readable_prefix(GuestAddress{left+i},count-i);b=memory.readable_prefix(GuestAddress{right+i},count-i);}
        catch(const MemoryFault&){
            // 保留原本先左後右的逐 byte 故障地址、寬度與訊息。
            const auto x=memory.load(GuestAddress{left+i},8),y=memory.load(GuestAddress{right+i},8);
            if(x!=y)return static_cast<int>(x)-static_cast<int>(y);if(!x)return 0;++i;continue;
        }
        const auto size=std::min(a.size(),b.size());std::size_t at=0;
#if defined(__aarch64__)
        if(size>=16){
            if(a[0]!=b[0])return static_cast<int>(a[0])-b[0];if(!a[0])return 0;at=1;
        }
        for(;size-at>=16;at+=16){
            const auto x=vld1q_u8(a.data()+at),y=vld1q_u8(b.data()+at);
            if(vminvq_u8(vceqq_u8(x,y))!=255 || vminvq_u8(x)==0)break;
        }
#endif
        for(;at<size;++at){const auto x=a[at],y=b[at];if(x!=y)return static_cast<int>(x)-y;if(!x)return 0;}
        i+=size;
    }
    return 0;
}
std::vector<std::u16string> parse_windows_arguments(std::u16string_view input) {
    std::vector<std::u16string> result;
    std::size_t at = 0;
    while (at < input.size()) {
        while (at < input.size() && (input[at] == u' ' || input[at] == u'\t')) ++at;
        if (at == input.size()) break;
        std::u16string item; bool quoted = false;
        while (at < input.size() && (quoted || (input[at] != u' ' && input[at] != u'\t'))) {
            std::size_t slashes = 0;
            while (at < input.size() && input[at] == u'\\') { ++slashes; ++at; }
            if (at < input.size() && input[at] == u'"') {
                item.append(slashes / 2, u'\\');
                if (slashes % 2) item.push_back(u'"');
                else if (quoted && at + 1 < input.size() && input[at + 1] == u'"') { item.push_back(u'"'); ++at; }
                else quoted = !quoted;
                ++at;
            } else {
                item.append(slashes, u'\\');
                if (at < input.size() && (quoted || (input[at] != u' ' && input[at] != u'\t'))) item.push_back(input[at++]);
            }
        }
        result.push_back(std::move(item));
    }
    return result;
}
namespace {
std::vector<std::uint8_t> bytes_of(std::string_view value) {
    std::vector<std::uint8_t> bytes(value.begin(), value.end()); bytes.push_back(0); return bytes;
}
bool crt_format_symbol(std::string_view symbol) noexcept {
    // scanf 家族走 windows_crt_scan：名稱也是 __stdio_common_vs 開頭，當成 printf 會把輸出參數的指標寫回來源字串。
    if(symbol.find("scanf")!=symbol.npos)return false;
    if(symbol.starts_with("__conio_common_vc") || symbol.starts_with("_cprintf") || symbol.starts_with("_cwprintf") || symbol.starts_with("_vcprintf") || symbol.starts_with("_vcwprintf"))return true;
    if(symbol=="__stdio_common_vfprintf" || symbol=="__stdio_common_vfwprintf" || symbol=="__stdio_common_vfprintf_s" || symbol=="__stdio_common_vfwprintf_s" ||
       symbol=="__stdio_common_vfprintf_p" || symbol=="__stdio_common_vfwprintf_p" || symbol.starts_with("__stdio_common_vs"))return true;
    // 具名入口：去掉 _l、舊式雙底線、_p、_c、_s 與前導底線後，基底屬於 printf 家族即由同一格式化核心處理（形狀由 parse_crt_format_layout 決定）。
    if(symbol.ends_with("_l"))symbol.remove_suffix(2);
    if(symbol.starts_with("__"))symbol.remove_prefix(1);
    for(const std::string_view suffix:{"_p","_c","_s"})if(symbol.ends_with(suffix))symbol.remove_suffix(2);
    if(symbol.starts_with('_'))symbol.remove_prefix(1);
    constexpr std::string_view bases[]{"printf","vprintf","wprintf","vwprintf","fprintf","vfprintf","fwprintf","vfwprintf","sprintf","vsprintf","swprintf","vswprintf",
        "snprintf","vsnprintf","snwprintf","vsnwprintf","scprintf","vscprintf","scwprintf","vscwprintf"};
    return std::find(std::begin(bases),std::end(bases),symbol)!=std::end(bases);
}
struct CrtFormatLayout {
    bool common{},common_stream{},common_buffer{},stream{},standard_output{},counting{};
    bool wide{},secure{},limited{},unbounded{},va{},underscore{};
    unsigned format_index{};
    bool console{},positional{},explicit_locale{};
    // _c 計數版、具名位置參數緩衝區版與 _swprintf_l：UCRT 選項 0 的截斷（以 NUL 結尾、超出時回 -1）。
    bool counted{};
};
CrtFormatLayout parse_crt_format_layout(std::string_view symbol){
    CrtFormatLayout result;
    result.console=symbol.starts_with("__conio_common_") || symbol.starts_with("_cprintf") || symbol.starts_with("_cwprintf") || symbol.starts_with("_vcprintf") || symbol.starts_with("_vcwprintf");
    result.common=symbol.starts_with("__stdio_common_") || symbol.starts_with("__conio_common_");
    result.explicit_locale=symbol.ends_with("_l");if(result.explicit_locale)symbol.remove_suffix(2);
    result.positional=symbol.ends_with("_p");
    // *_s 串流版本只多格式驗證（無效格式走 invalid parameter），輸出語義與一般串流版本相同。
    result.common_stream=symbol=="__stdio_common_vfprintf" || symbol=="__stdio_common_vfwprintf" || symbol=="__stdio_common_vfprintf_s" || symbol=="__stdio_common_vfwprintf_s" || symbol=="__stdio_common_vfprintf_p" || symbol=="__stdio_common_vfwprintf_p";
    result.common_buffer=result.common && !result.common_stream && !result.console;
    // 具名入口的基底：去掉舊式雙底線（__swprintf_l）、位置參數 _p、計數版 _c、安全版 _s 與前導底線，再依基底判斷參數形狀。
    std::string_view base=symbol;bool legacy_double=false;
    if(!result.common){
        if(base.starts_with("__")){base.remove_prefix(1);legacy_double=true;}
        if(result.positional)base.remove_suffix(2);
        if(base.ends_with("_c")){base.remove_suffix(2);result.counted=true;}
        if(base.ends_with("_s"))base.remove_suffix(2);
        if(base.starts_with('_'))base.remove_prefix(1);
    }
    const bool named=!result.common && !result.console;
    result.standard_output=named && (base=="printf" || base=="vprintf" || base=="wprintf" || base=="vwprintf");
    result.stream=result.standard_output || result.common_stream || (named && (base=="fprintf" || base=="vfprintf" || base=="fwprintf" || base=="vfwprintf"));
    result.counting=named && (base=="scprintf" || base=="vscprintf" || base=="scwprintf" || base=="vscwprintf");
    result.wide=symbol.find("wprintf")!=symbol.npos;result.secure=symbol.ends_with("_s");
    result.limited=result.secure && (symbol.starts_with("_sn") || symbol.starts_with("_vsn") || symbol.starts_with("__stdio_common_vsn"));
    // 沒有容量參數：sprintf／vsprintf 與舊式（不帶 count）的 swprintf／vswprintf、_swprintf、__swprintf_l，以及其 _l 版本。
    const bool narrow_buffer=named && (base=="sprintf" || base=="vsprintf"),wide_buffer=named && (base=="swprintf" || base=="vswprintf");
    result.unbounded=!result.secure && !result.positional && !result.counted && (narrow_buffer || (wide_buffer && (legacy_double || !result.explicit_locale)));
    // 具名的位置參數緩衝區版（_sprintf_p、_swprintf_p）與現代 _swprintf_l（buffer, count, format, locale）採 UCRT 選項 0 的截斷。
    if((narrow_buffer || wide_buffer) && !result.secure && (result.positional || (wide_buffer && result.explicit_locale && !legacy_double)))result.counted=true;
    result.va=result.common || symbol.starts_with('v') || symbol.starts_with("_v") || symbol.starts_with("__v");
    result.underscore=symbol.starts_with('_');
    result.format_index=result.console?(result.common?1U:0U):result.common_buffer?(result.limited?4U:3U):result.common_stream?2:
        result.standard_output || result.counting?0:result.stream || result.unbounded?1:result.limited?3:2;
    return result;
}
// 具名 printf 變體（舊 msvcr* 與 msvcrt 的 _l／_p／_s／_c 版本）：參數個數＝固定參數到格式字串，再加 locale 與 va_list。
std::span<const WindowsServiceDescriptor> crt_format_variant_descriptors(){
    static constexpr std::string_view names[]{
        "_printf_l","_printf_p","_printf_p_l","_printf_s_l","printf_s","_vprintf_l","_vprintf_p","_vprintf_p_l","_vprintf_s_l","vprintf_s",
        "_wprintf_l","_wprintf_p","_wprintf_p_l","_wprintf_s_l","wprintf_s","_vwprintf_l","_vwprintf_p","_vwprintf_p_l","_vwprintf_s_l","vwprintf_s",
        "_fprintf_l","_fprintf_p","_fprintf_p_l","_fprintf_s_l","fprintf_s","_vfprintf_l","_vfprintf_p","_vfprintf_p_l","_vfprintf_s_l","vfprintf_s",
        "_fwprintf_l","_fwprintf_p","_fwprintf_p_l","_fwprintf_s_l","fwprintf_s","_vfwprintf_l","_vfwprintf_p","_vfwprintf_p_l","_vfwprintf_s_l","vfwprintf_s",
        "_scprintf_l","_scprintf_p","_scprintf_p_l","_vscprintf_l","_vscprintf_p","_vscprintf_p_l",
        "_scwprintf_l","_scwprintf_p","_scwprintf_p_l","_vscwprintf_l","_vscwprintf_p","_vscwprintf_p_l",
        "_sprintf_l","_sprintf_p","_sprintf_p_l","_sprintf_s_l","_vsprintf_l","_vsprintf_p","_vsprintf_p_l","_vsprintf_s_l",
        "_snprintf_c","_snprintf_c_l","_snprintf_l","_snprintf_s_l","_vsnprintf_c","_vsnprintf_c_l","_vsnprintf_l","_vsnprintf_s_l",
        "_snwprintf_l","_snwprintf_s_l","_vsnwprintf_l","_vsnwprintf_s_l",
        "swprintf","vswprintf","_swprintf","_vswprintf","__swprintf_l","__vswprintf_l","_swprintf_c","_swprintf_c_l","_vswprintf_c","_vswprintf_c_l",
        "_vswprintf_l","_swprintf_p","_swprintf_p_l","_vswprintf_p","_vswprintf_p_l","_swprintf_s_l","_vswprintf_s_l"};
    static const auto table=[]{
        std::vector<WindowsServiceDescriptor> out;
        for(const auto name:names){const auto layout=parse_crt_format_layout(name);
            out.push_back({"crt",name,layout.format_index+1U+(layout.explicit_locale?1U:0U)+(layout.va?1U:0U)});}
        return out;
    }();
    return table;
}
std::vector<WindowsServiceDescriptor> legacy_output_descriptors(std::span<const WindowsServiceDescriptor> base){
    std::vector<WindowsServiceDescriptor> result;
    for(const auto& op:crt_output_format::debug_new_exports)
        result.push_back({"msvcrtd.dll",op.name,op.arguments,0,0,0,true});
    for(const auto& owner:crt_output_format::vc7_allocators){
        for(auto entry:base){
            if(entry.family!="crt")continue;
            const bool allocator=crt_output_format::allocation_service(entry.symbol) &&
                                 entry.symbol.find("recalloc")==entry.symbol.npos;
            if(!allocator && !crt_output_format::new_handler_service(entry.symbol))continue;
            entry.family=owner.module;
            entry.caller_cleanup=true;
            result.push_back(entry);
        }
        result.push_back({owner.module,"?set_new_handler@@YAP6AXXZP6AXXZ@Z",1,0,0,0,true});
    }
    for(const auto& owner:crt_output_format::providers){
        result.push_back({owner.module,"_get_output_format",0,0,0,0,true});
        result.push_back({owner.module,"_set_output_format",1,0,0,1,true});
        if(owner.index){
            for(const auto& op:crt_output_format::retry_exports)
                result.push_back({owner.module,op.name,op.arguments,0,0,0,true});
            for(auto item:base){
                if(item.family!="crt" || (!crt_output_format::new_handler_service(item.symbol) &&
                   !crt_output_format::allocation_service(item.symbol)))continue;
                item.family=owner.module;item.caller_cleanup=true;result.push_back(item);
            }
            for(bool win32:{true,false})result.push_back({owner.module,crt_output_format::new_handler_integer(win32),1,0,0,0,true});
            result.push_back({owner.module,"?set_new_handler@@YAP6AXXZP6AXXZ@Z",1,0,0,0,true});
        }
        // 保留每一個具名格式化入口的 cdecl 與原有參數。UCRT common 入口自行接收 options。
        for(const auto group:{base,crt_format_variant_descriptors()})for(auto item:group){
            if(item.family!="crt" || !crt_format_symbol(item.symbol) || item.symbol.starts_with("__conio_common_") ||
               item.symbol.starts_with("__stdio_common_"))continue;
            item.family=owner.module;item.caller_cleanup=true;
            result.push_back(item);
        }
    }
    return result;
}
std::uint64_t printf_options(const WindowsCall& arg,bool common,const crt_output_format::Provider* owner,
                             GuestMemory& memory,const std::map<std::uint64_t,RuntimeImage>& images,bool x86){
    if(!owner)return common?arg(0):0;
    const auto cell=crt_output_format::flag_cell(images,x86,*owner);
    return x64arm_crt_output_options(crt_output_format::load_flag(memory,cell));
}
CrtFormatLayout crt_format_layout(const WindowsServiceDescriptor& service){
    static const bool cached=[] {const auto* setting=std::getenv("X64ARM_CRT_FORMAT_PROVIDER");return !setting || std::string_view(setting)!="0";}();
    if(!cached)return parse_crt_format_layout(service.symbol);
    const auto table=runtime_service_descriptors();
    const auto address=reinterpret_cast<std::uintptr_t>(&service),begin=reinterpret_cast<std::uintptr_t>(table.data());
    if(address<begin || address-begin>=table.size_bytes() || (address-begin)%sizeof(WindowsServiceDescriptor))
        return parse_crt_format_layout(service.symbol);
    // API 的 ABI 形狀不隨呼叫改變；只快取 descriptor 的常數，客體格式字串及
    // options、locale、容量、va_list 仍逐次檢查，不快取客體資料或可變記憶體。
    static const auto layouts=[table]{
        std::vector<CrtFormatLayout> result(table.size());
        for(std::size_t index=0;index<table.size();++index)
            if(crt_format_symbol(table[index].symbol))result[index]=parse_crt_format_layout(table[index].symbol);
        return result;
    }();
    return layouts[(address-begin)/sizeof(WindowsServiceDescriptor)];
}
struct FormatError {unsigned code;};
struct Formatted {std::u16string text;unsigned encoding_error{};bool failed{};};
enum class FormatArgumentKind {Integer,Floating,Pointer};
Formatted format(GuestMemory& memory,std::u16string_view specification,bool wide,bool wide_strings,unsigned pointer_size,bool three_digit_exponents,bool legacy_msvcrt,
                 bool positional,bool inspect,std::uint64_t count_cell,const CrtLocaleCategory& locale,std::u16string_view decimal_symbol,
                 const std::function<std::uint64_t(unsigned,unsigned,FormatArgumentKind)>& next){
    Formatted result;auto& output=result.text;
    for(std::size_t at=0;at<specification.size();){
        if(specification[at]!=u'%'){output.push_back(specification[at++]);continue;}
        ++at;if(at<specification.size() && specification[at]==u'%'){output.push_back(u'%');++at;continue;}
        const auto decimal=[&]{unsigned value=0;while(at<specification.size() && specification[at]>=u'0' && specification[at]<=u'9'){if(value>6553)throw FormatError{22};value=value*10+static_cast<unsigned>(specification[at++]-u'0');}return value;};
        const auto position=[&]{
            if(!positional)return 0U;const auto saved=at;const auto value=decimal();
            if(at>saved && at<specification.size() && specification[at]==u'$'){++at;if(!value || value>100)throw FormatError{22};return value;}
            at=saved;return 0U;
        };
        const auto argument=position();
        std::string flags;
        while(at<specification.size() && std::u16string_view(u"-+ #0").find(specification[at])!=std::u16string_view::npos)flags+=static_cast<char>(specification[at++]);
        int width=0,precision=-1;
        if(at<specification.size() && specification[at]==u'*'){++at;width=static_cast<std::int32_t>(next(4,position(),FormatArgumentKind::Integer));}else width=static_cast<int>(decimal());
        if(at<specification.size() && specification[at]==u'.'){++at;if(at<specification.size() && specification[at]==u'*'){++at;precision=static_cast<std::int32_t>(next(4,position(),FormatArgumentKind::Integer));}else precision=static_cast<int>(decimal());}
        if(width<-65536 || width>65536 || precision>65536)throw FormatError{22};if(width<0){flags+='-';width=-width;}
        std::u16string_view length;
        while(at<specification.size() && x64arm_crt_legacy_size(specification[at],legacy_msvcrt?8:0))++at;
        const auto length_at=at;
        if(specification.substr(at,3)==u"I64" || specification.substr(at,3)==u"I32")at+=3;
        else if(specification.substr(at,2)==u"ll" || specification.substr(at,2)==u"hh")at+=2;
        else if(at<specification.size() && std::u16string_view(u"hlztjLIwT").find(specification[at])!=std::u16string_view::npos)++at;
        length=specification.substr(length_at,at-length_at);
        while(at<specification.size() && x64arm_crt_legacy_size(specification[at],legacy_msvcrt?8:0))++at;
        if(at==specification.size())throw FormatError{22};const auto conversion=specification[at++];
        const bool integer=std::u16string_view(u"diouxX").find(conversion)!=std::u16string_view::npos;
        const bool floating=std::u16string_view(u"fFeEgGaA").find(conversion)!=std::u16string_view::npos;
        const bool string=conversion==u's' || conversion==u'S',character=conversion==u'c' || conversion==u'C';
        if(!integer && !floating && !string && !character && conversion!=u'p' && conversion!=u'n')throw FormatError{22};
        const bool pointer_integer=length==u"z" || length==u"t" || length==u"I";
        const unsigned integer_bits=length==u"ll" || length==u"I64" || length==u"j"?64:pointer_integer?pointer_size*8:length==u"h"?16:length==u"hh"?8:32;
        if((integer || conversion==u'n') && (length==u"L" || length==u"w"))throw FormatError{22};
        if(floating && !length.empty() && length!=u"l" && length!=u"L")throw FormatError{22};
        if((string || character) && !length.empty() && length!=u"h" && length!=u"l" && length!=u"w" && length!=u"T")throw FormatError{22};
        // UCRT 的 T 修飾子（%Ts、%Tc）取函式本身的字元寬度，不受舊式寬字串選項影響；其餘轉換不接受。
        if(length==u"T" && !string && !character)throw FormatError{22};
        const unsigned size=floating?8:integer?std::max(4U,integer_bits/8):character?4:pointer_size;
        const auto value=next(size,argument,floating?FormatArgumentKind::Floating:integer || character?FormatArgumentKind::Integer:FormatArgumentKind::Pointer);
        if(inspect)continue;
        if(conversion==u'n'){
            // worker 的試跑路徑不帶狀態格，由協調者完成客體寫回及例外處理。
            if(!count_cell || !memory.load(GuestAddress{count_cell},32))throw FormatError{22};
            memory.store(GuestAddress{value},static_cast<std::uint8_t>(integer_bits),output.size());
            continue;
        }
        std::u16string rendered;
        if(string || character){
            const bool opposite=conversion==u'S' || conversion==u'C';const bool source_wide=length==u"T"?wide:length==u"l" || length==u"w" || (length.empty() && (opposite?!wide_strings:wide_strings));
            if(character){
                const auto c=static_cast<char16_t>(value&(source_wide?65535:255));
                if(source_wide==wide)rendered.push_back(c);
                else if(source_wide){const auto bytes=windows_crt_encode({&c,1},locale.codepage);if(!bytes){result.encoding_error=42;continue;}for(const auto byte:*bytes)rendered+=byte;}
                else {const std::array<std::uint8_t,1> bytes{static_cast<std::uint8_t>(c)};const auto decoded=windows_crt_decode(bytes,locale.codepage);
                    if(decoded.status!=CrtDecodedCharacter::Status::Complete || decoded.character>65535){result.encoding_error=42;continue;}rendered+=static_cast<char16_t>(decoded.character);}
            }
            else if(!value)rendered=u"(null)";
            else if(source_wide!=wide){
                // 跨寬度轉換以完整字元為單位，precision 計算輸出單位；不可切斷 DBCS／UTF-8 或 surrogate pair。
                std::uint64_t offset=0;const auto limit=precision<0?UINT64_C(1048576):static_cast<std::uint64_t>(precision);
                while(rendered.size()<limit){
                    std::u16string converted;
                    if(source_wide){
                        auto c=static_cast<char16_t>(memory.load(GuestAddress{value+offset},16));if(!c)break;offset+=2;
                        std::u16string units(1,c);
                        if(c>=0xd800 && c<=0xdbff){units+=static_cast<char16_t>(memory.load(GuestAddress{value+offset},16));offset+=2;}
                        const auto bytes=windows_crt_encode(units,locale.codepage);
                        if(!bytes){result.encoding_error=42;result.failed=true;return result;}for(const auto byte:*bytes)converted+=byte;
                    }else {
                        std::array<std::uint8_t,4> bytes{};CrtDecodedCharacter decoded;bool end=false;
                        for(std::size_t n=0;n<std::min<std::size_t>(bytes.size(),locale.maximum_character_bytes);++n){
                            bytes[n]=static_cast<std::uint8_t>(memory.load(GuestAddress{value+offset+n},8));
                            if(!bytes[n] && !n){end=true;break;}
                            decoded=windows_crt_decode(std::span(bytes).first(n+1),locale.codepage);
                            if(decoded.status!=CrtDecodedCharacter::Status::Partial || !bytes[n])break;
                        }
                        if(end)break;
                        if(decoded.status!=CrtDecodedCharacter::Status::Complete){result.encoding_error=42;result.failed=true;return result;}
                        offset+=decoded.bytes;
                        if(decoded.character<=65535)converted+=static_cast<char16_t>(decoded.character);
                        else {const auto cp=decoded.character-0x10000;converted+=static_cast<char16_t>(0xd800+(cp>>10));converted+=static_cast<char16_t>(0xdc00+(cp&1023));}
                    }
                    if(converted.size()>limit-rendered.size())break;rendered+=converted;
                    if(offset>UINT64_C(4194304))throw HostCallFault("CRT 轉碼字串超過上限");
                }
            }
            else {
                const auto limit=precision<0?UINT64_C(1048576):static_cast<std::uint64_t>(precision);const unsigned unit=source_wide?2:1;
                static const bool batched=[] {const auto* setting=std::getenv("X64ARM_CRT_FORMAT_PROVIDER");return !setting || std::string_view(setting)!="0";}();
                if(batched){
                    // 沿用 GuestMemory 的可讀前綴，不逐字重查映射。精度上限內才
                    // 借用；跨映射的單一 UTF-16 字元仍由原 16-bit load 處理故障。
                    bool terminated=false;
                    for(std::uint64_t i=0;i<limit && !terminated;){
                        if(i>(UINT64_MAX-value)/unit)throw HostCallFault("CRT 字串位址溢位");
                        const GuestAddress address{value+i*unit};
                        std::span<const std::uint8_t> bytes;
                        try{bytes=memory.readable_prefix(address,static_cast<std::size_t>(std::min<std::uint64_t>(limit-i,256))*unit);}
                        catch(const MemoryFault&){(void)memory.load(address,static_cast<std::uint8_t>(unit*8));throw;}
                        const auto count=std::max<std::size_t>(1,bytes.size()/unit);
                        for(std::size_t unit_index=0;unit_index<count;++unit_index){
                            const auto c=bytes.size()<unit?static_cast<char16_t>(memory.load(address,static_cast<std::uint8_t>(unit*8))):
                                static_cast<char16_t>(bytes[unit_index*unit]|(source_wide?static_cast<unsigned>(bytes[unit_index*unit+1])<<8:0));
                            if(!c){terminated=true;break;}
                            if(!wide && c>255){result.encoding_error=42;result.failed=true;return result;}
                            rendered.push_back(c);++i;
                            if(precision<0 && i==limit)throw HostCallFault("CRT 格式字串超過上限");
                        }
                    }
                }else {
                    for(std::uint64_t i=0;i<limit;++i){if(i>(UINT64_MAX-value)/unit)throw HostCallFault("CRT 字串位址溢位");const auto c=static_cast<char16_t>(memory.load(GuestAddress{value+i*unit},static_cast<std::uint8_t>(unit*8)));if(!c)break;
                        if(!wide && c>255){result.encoding_error=42;result.failed=true;return result;}rendered.push_back(c);
                        if(precision<0 && i+1==limit)throw HostCallFault("CRT 格式字串超過上限");
                    }
                }
            }
            if(string && precision>=0 && rendered.size()>static_cast<std::size_t>(precision))rendered.resize(static_cast<std::size_t>(precision));
            if(rendered.size()<static_cast<std::size_t>(width)){const std::u16string pad(static_cast<std::size_t>(width)-rendered.size(),u' ');if(flags.find('-')!=flags.npos)rendered+=pad;else rendered=pad+rendered;}
        }else {
            // 指數新增一位後，才知道欄位需要幾個空白或前導零。
            const bool pad_exponent=three_digit_exponents && (conversion==u'e' || conversion==u'E' || conversion==u'g' || conversion==u'G');
            std::string pattern="%"+flags+(width && !pad_exponent?std::to_string(width):"")+(precision>=0?"."+std::to_string(precision):"");
            // 先以不清零的小型堆疊緩衝格式化；超出時再配置剛好大小重做。上限與錯誤碼同原本 131200 bytes 的緩衝。
            // 原寫法每個數值轉換都清零 128 KiB，占 sprintf 服務時間六成以上。
            const auto render=[&](auto argument)->std::string{
                constexpr std::size_t limit=131200;std::array<char,512> small;
                const int count=std::snprintf(small.data(),small.size(),pattern.c_str(),argument);
                if(count<0 || static_cast<std::size_t>(count)>=limit)throw FormatError{22};
                if(static_cast<std::size_t>(count)<small.size())return std::string(small.data(),static_cast<std::size_t>(count));
                std::string large(static_cast<std::size_t>(count)+1,'\0');
                if(std::snprintf(large.data(),large.size(),pattern.c_str(),argument)!=count)throw FormatError{22};
                large.resize(static_cast<std::size_t>(count));return large;
            };
            std::string number;
            bool special=false;
            if(floating){
                if(const auto nonfinite=detail::crt_nonfinite_format(value,static_cast<char>(conversion),flags,static_cast<unsigned>(width),precision,legacy_msvcrt,three_digit_exponents)){
                    number=*nonfinite;special=true;
                }else {pattern+=static_cast<char>(conversion);number=render(std::bit_cast<double>(value));}
            }
            else {
                unsigned numeric_flags=0;for(const auto flag:flags)numeric_flags|=x64arm_crt_format_flag(static_cast<unsigned char>(flag));
                auto digits=x64arm_crt_integer(value,integer_bits,conversion,numeric_flags,static_cast<unsigned>(width),precision,pointer_size);
                number.append(digits.spaces,' ');number.append(digits.prefix,digits.prefix_count);number.append(digits.zeros,'0');
                while(digits.count)number+=digits.digits[--digits.count];number.append(digits.trailing,' ');
            }
            if(pad_exponent && !special){const auto exponent=number.find_last_of("eE");if(exponent!=number.npos && exponent+4==number.size() && (number[exponent+1]=='+' || number[exponent+1]=='-'))number.insert(exponent+2,1,'0');}
            rendered.assign(number.begin(),number.end());
            if(floating && decimal_symbol!=u".")if(const auto point=rendered.find(u'.');point!=rendered.npos){
                std::u16string replacement;if(wide)replacement=decimal_symbol;
                else {const auto bytes=windows_crt_encode(decimal_symbol,locale.codepage);if(!bytes){result.encoding_error=42;result.failed=true;return result;}for(const auto byte:*bytes)replacement+=byte;}
                rendered.replace(point,1,replacement);
            }
            if(pad_exponent && !special && rendered.size()<static_cast<unsigned>(width)){
                const auto padding=static_cast<unsigned>(width)-rendered.size();
                if(flags.find('-')!=flags.npos)rendered.append(padding,u' ');
                else if(flags.find('0')!=flags.npos){
                    const bool sign=!rendered.empty() && (rendered.front()==u'+' || rendered.front()==u'-' || rendered.front()==u' ');
                    rendered.insert(sign?1:0,padding,u'0');
                }else rendered.insert(0,padding,u' ');
            }
        }
        if(output.size()+rendered.size()>WindowsServices::output_limit/(wide?2U:1U))throw HostCallFault("CRT 格式輸出超過上限");output+=rendered;
    }
    return result;
}
// 格式讀取與 ABI 解包共用同一實作；只讀客體記憶體，不提交 errno、回呼或輸出。
// 強制內聯保留既有單核入口的資料流，worker 只省去服務協調。
__attribute__((always_inline)) inline Formatted format_arguments(const GuestState& state,GuestMemory& memory,
        const WindowsCall& arg,const CrtFormatLayout& layout,std::uint64_t fmt,
        std::uint64_t options,bool legacy_provider,bool x86_,std::uint64_t count_cell,const CrtLocaleObject& locale,std::u16string& specification){
    const auto& [common,common_stream,common_buffer,stream,standard_output,counting,
                 wide,secure,limited,unbounded,va,underscore,format_index,console,positional,explicit_locale,counted]=layout;
    unsigned index=format_index+1+(explicit_locale?1U:0U);
    std::uint64_t list=va?arg(common?format_index+2:index):0;
    if(wide)specification=read_utf16(memory,GuestAddress{fmt});
    else {const auto bytes=read_ansi(memory,fmt);for(const auto c:bytes)specification.push_back(static_cast<unsigned char>(c));}
    const auto read_argument=[&](unsigned size){
        if(va){const auto value=memory.load(GuestAddress{list},static_cast<std::uint8_t>(size*8));list+=x86_?size:8;return value;}
        if(x86_){const auto value=memory.load(GuestAddress{state.reg(Gpr::Rsp)+4ULL*(index+1)},static_cast<std::uint8_t>(size*8));index+=size/4;return value;}return arg(index++);
    };
    const auto decimal=windows_crt_numeric(locale.categories[4]).decimal;
    const auto run=[&](bool inspect,const std::function<std::uint64_t(unsigned,unsigned,FormatArgumentKind)>& next){
        return format(memory,specification,wide,wide && (!common || (options&4)),x86_?4:8,(common || legacy_provider)?(options&0x10)!=0:underscore,(common || legacy_provider) && (options&8),
                      positional,inspect,count_cell,locale.categories[2],decimal,next);
    };
    struct Argument {unsigned size{},position{};FormatArgumentKind kind{};std::uint64_t value{};};
    std::vector<Argument> slots;bool indexed=false;
    if(positional){
        std::vector<Argument> uses;
        (void)run(true,[&](unsigned size,unsigned position,FormatArgumentKind kind){uses.push_back({size,position,kind,0});indexed|=position!=0;return UINT64_C(0);});
        if(indexed){
            for(const auto& use:uses){
                if(!use.position)throw FormatError{22};if(slots.size()<use.position)slots.resize(use.position);
                auto& slot=slots[use.position-1];if(slot.size && (slot.size!=use.size || slot.kind!=use.kind))throw FormatError{22};slot=use;
            }
            // 先依參數次序讀取完整 ABI，x86 的 double／I64 佔兩個 stack slot。
            for(auto& slot:slots){if(!slot.size)throw FormatError{22};slot.value=read_argument(slot.size);}
        }
    }
    return run(false,[&](unsigned size,unsigned position,FormatArgumentKind){return indexed?slots.at(position-1).value:read_argument(size);});

}
struct CrtBufferOutput {
    std::vector<std::uint8_t> bytes;
    std::uint64_t result{};
    unsigned invalid_parameter{},errno_after_write{};
};
__attribute__((always_inline)) inline CrtBufferOutput format_buffer_output(const Formatted& formatted,
        const CrtFormatLayout& layout,std::uint64_t capacity,std::uint64_t limit,std::uint64_t options,bool x86){
    const auto& text=formatted.text;CrtBufferOutput output;
    const unsigned mode=(layout.secure?X64ARM_FMT_SECURE:0U)|(layout.limited?X64ARM_FMT_LIMITED:0U)|
        (layout.common_buffer || layout.counted?X64ARM_FMT_COMMON:0U)|(layout.underscore?X64ARM_FMT_LEGACY:0U);
    const auto plan=x64arm_crt_buffer_plan(text.size(),formatted.failed,capacity,limit,x86?UINT32_MAX:UINT64_MAX,options,mode);
    output.result=plan.result;output.invalid_parameter=plan.invalid_parameter;output.errno_after_write=plan.errno_after_write;
    if(plan.invalid_parameter)return output;
    const auto length=plan.length;
    if(capacity){
        auto& bytes=output.bytes;bytes.reserve(static_cast<std::size_t>((length+1)*(layout.wide?2:1)));
        for(std::uint64_t i=0;i<length;++i){bytes.push_back(static_cast<std::uint8_t>(text[i]));if(layout.wide)bytes.push_back(static_cast<std::uint8_t>(text[i]>>8));}
        if(plan.terminate)bytes.resize(bytes.size()+(layout.wide?2:1));
    }
    return output;
}

}
std::u16string render_message_insert(GuestMemory& memory,std::u16string_view pattern,bool wide_strings,
                                     std::span<const std::uint64_t> values){
    // FormatMessage 的窄字串使用客體 ACP，不依賴呼叫端的 CRT locale。
    static thread_local CrtLocaleCategory locale=[]{
        CrtLocaleCategory value;value.codepage=65001;value.maximum_character_bytes=4;return value;
    }();
    if(locale.codepage!=process_ansi_codepage()){
        if(auto page=windows_nls_codepage(process_ansi_codepage()))locale=std::move(*page);
        else {locale=CrtLocaleCategory{};locale.codepage=65001;locale.maximum_character_bytes=4;}
    }
    const unsigned unit=memory.execution_mode()==ExecutionMode::X86?4U:8U;
    const auto next=[&](unsigned,unsigned,FormatArgumentKind){
        if(values.empty())throw FormatError{22};
        const auto value=values.front();values=values.subspan(1);return value;
    };
    try{
        auto rendered=format(memory,u"%"+std::u16string(pattern),true,wide_strings,unit,false,false,
                             false,false,0,locale,u".",next);
        if(rendered.failed || rendered.encoding_error || !values.empty())throw FormatError{22};
        return std::move(rendered.text);
    }catch(const FormatError&){throw std::invalid_argument("訊息插入格式或參數無效");}
}
std::uint64_t WindowsServices::runtime_allocate(GuestMemory& memory, std::span<const std::uint8_t> bytes, std::size_t size, std::size_t alignment) {
    size = std::max({std::size_t{1}, size, bytes.size()});
    if(!std::has_single_bit(alignment) || alignment>65536)throw std::invalid_argument("CRT／TLS 對齊無效");
    alignment=std::max<std::size_t>(16,alignment);
    if(size>memory.limit() || size>SIZE_MAX-15)throw std::bad_alloc();
    const auto rounded = (size + 15) & ~std::size_t{15};
    auto offset=(runtime_.arena_next+alignment-1)&~(std::uint64_t{alignment}-1);
    if(offset>runtime_.arena_capacity || rounded>runtime_.arena_capacity-offset){
        constexpr std::uint64_t granularity=65536;
        const auto capacity=std::max(granularity,(std::uint64_t{rounded}+4095)&~UINT64_C(4095));
        if(capacity>memory.remaining_capacity())throw std::bad_alloc();
        const auto base=find_free_virtual_range(memory,capacity,granularity,granularity,user_address_limit(),runtime_.next_virtual);
        if(!base)throw std::bad_alloc();
        memory.map(GuestAddress{base},static_cast<std::size_t>(capacity),read_write);
        runtime_.arena_base=base;runtime_.arena_capacity=capacity;runtime_.arena_next=0;offset=0;
        runtime_.next_virtual=(base+capacity+granularity-1)&~(granularity-1);
    }
    const auto address = (runtime_.arena_base?runtime_.arena_base:runtime_base_.value)+offset;
    memory.write(GuestAddress{address}, bytes);runtime_.arena_next=offset+rounded;return address;
}
void WindowsServices::configure_runtime_arguments(GuestMemory& memory,std::u16string_view command_line,std::uint64_t wide_address){
    command_line_address_=GuestAddress{wide_address};
    runtime_.command_ansi = runtime_allocate(memory, bytes_of(utf16_to_ansi(command_line)));
    std::vector<std::uint64_t> pointers;
    std::vector<std::uint64_t> wide_pointers;
    for (const auto& item : parse_windows_arguments(command_line)) {
        pointers.push_back(runtime_allocate(memory, bytes_of(utf16_to_ansi(item))));
        wide_pointers.push_back(runtime_allocate(memory, utf16_bytes(item)));
    }
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    const auto argv = runtime_allocate(memory, {}, (pointers.size() + 1) * unit);
    for (std::size_t i = 0; i < pointers.size(); ++i) memory.store(GuestAddress{argv + i * unit}, bits, pointers[i]);
    memory.store(GuestAddress{runtime_.argc_cell}, 32, pointers.size()); memory.store(GuestAddress{runtime_.argv_cell}, bits, argv);
    const auto wargv = runtime_allocate(memory, {}, (wide_pointers.size() + 1) * unit);
    for (std::size_t i = 0; i < wide_pointers.size(); ++i) memory.store(GuestAddress{wargv + i * unit}, bits, wide_pointers[i]);
    memory.store(GuestAddress{runtime_.wargv_cell}, bits, wargv);
    runtime_.initial_argc=static_cast<std::uint32_t>(pointers.size());
    runtime_.initial_argv={argv,wargv};
    memory.store(GuestAddress{runtime_base_.value + 48}, bits, runtime_.command_ansi);
    // CRT 資料匯出保存指標，而非字串本身；與 GetCommandLineW 共用程序文字。
    memory.store(GuestAddress{runtime_base_.value + 104}, bits, command_line_address_.value);
}
#include "crt_startup_arguments.inc"
void WindowsServices::initialize_runtime(GuestMemory& memory, std::u16string_view command_line) {
    startup_profile::Scope phase("services","initialize_runtime",true);
    runtime_.filetime_base = UINT64_C(116444736000000000) + static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::duration<std::int64_t,std::ratio<1,10000000>>>(std::chrono::system_clock::now().time_since_epoch()).count());
    // 先擷取一次熵來源，再隨服務狀態複製，確保 interpreter／JIT 使用同一輸入。
    {startup_profile::Scope entropy_phase("services","entropy",true);
    std::random_device entropy;
    if (entropy.entropy() > 0) {
        runtime_.entropy->resize(256);
        for (auto& value : *runtime_.entropy) value = entropy();
    }}
    memory.map(runtime_base_, 1024U * 1024U, read_write);
    initialize_msvcp100(memory);
    // gdi32 的調色盤掛鉤資料：初值為 gdi32 自己的 RealizePalette／SelectPalette 入口。
    for(unsigned i=0;i<2;++i){gdi_palette_hooks_[i]=runtime_allocate(memory,{},8);memory.store(GuestAddress{gdi_palette_hooks_[i]},x86_?32:64,resolve("gdi32.dll",i?"SelectPalette":"RealizePalette").value);}
    for (unsigned i=0;i<3;++i) {
        const auto layout=crt_file_layout(x86_);
        const auto stream=runtime_base_.value+0x800+i*layout.stride;
        memory.store(GuestAddress{stream+layout.flags},32,i?2:1);memory.store(GuestAddress{stream+layout.descriptor},32,i);
    }
    runtime_.argc_cell = runtime_base_.value;
    runtime_.argv_cell = runtime_base_.value + 8;
    runtime_.environ_cell = runtime_base_.value + 16;
    runtime_.fmode_cell = runtime_base_.value + 24;
    memory.store(GuestAddress{runtime_.fmode_cell},32,0x4000);
    runtime_.commode_cell = runtime_base_.value + 32;
    runtime_.errno_cell = runtime_base_.value + 40;
    runtime_.wargv_cell = runtime_base_.value + 56;
    runtime_.wenviron_cell = runtime_base_.value + 64;
    // 舊 MSVCRT 的資料匯出在第一個 locale 呼叫前即須可由 IAT 讀取。
    memory.store(GuestAddress{runtime_base_.value+128},32,1);
    runtime_.ctype_table=allocate_heap(memory,514U);
    if(!runtime_.ctype_table)throw std::bad_alloc{};
    const auto& initial_ctype=windows_crt_character_table(CrtLocaleCategory{});
    for(unsigned c=0;c<257;++c)memory.store(GuestAddress{runtime_.ctype_table+2*c},16,initial_ctype.masks[c]);
    memory.store(GuestAddress{runtime_base_.value+136},x86_?32:64,runtime_.ctype_table+2);
    // _dstbias 的 CRT 初始值（夏令與標準時間差 -3600 秒）；__dstbias 回傳此格。
    memory.store(GuestAddress{runtime_base_.value+crt_time::dstbias_offset},32,static_cast<std::uint32_t>(-3600));
    resolve_compat_version(memory); // CRT 的 _winver／_winmajor 等與 GetVersionEx 同一相容版本
    initialize_crt_wctype(memory);
    initialize_crt_version_data(memory);
    initialize_crt_multibyte(memory,runtime_base_.value,runtime_.crt_multibyte_codepage);
    initialize_crt_lowio(memory);
    initialize_crt_error_data(memory);
    configure_runtime_arguments(memory,command_line,command_line_address_.value);
    const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
    memory.store(GuestAddress{runtime_.environ_cell}, bits, runtime_allocate(memory, {}, unit));
    memory.store(GuestAddress{runtime_.wenviron_cell}, bits, runtime_allocate(memory, {}, unit));
    // 資料匯出可在第一次時間 API 呼叫前由 IAT 直接讀取。
    initialize_crt_timezone_names(memory);
    // 程序看到的是一致的 Windows 安裝位置；宿主路徑只由 filesystem 映射決定。
    runtime_.environment=guest_default_environment(true);
    detail::add_processor_environment(runtime_.environment,x86_,visible_processors(runtime_.processor_count,x86_).count());
    // 啟動端指定的環境變數（guest_environment_request.hpp）：由宿主直接啟動的程序以指定值為準。
    (void)detail::add_requested_guest_environment(runtime_.environment,true);
    runtime_.crt_environment=runtime_.environment;
    rebuild_crt_environment(memory,GuestState{});
    // 標準安裝位置、系統版本與機器識別碼：與既有沙箱登錄檔共用同一份佈建（system_registry_defaults.hpp）。
    (void)provision_system_registry(runtime_.registry,0,true,true);
    if(!builtin_components_provisioned(runtime_.registry))provision_builtin_components(runtime_.registry);
    {startup_profile::Scope network("services","network_configuration",true);
        if(runtime_.network.external_io && !runtime_.network.configuration->captured)
            (void)snapshot_network_configuration(*runtime_.network.configuration);
        (void)initialize_network_registry(runtime_.registry,*runtime_.network.configuration);}
}
void WindowsServices::configure_image(GuestState& state, GuestMemory& memory, RuntimeImage image) {
    validate_unwind(memory, image);
    configure_image_after_unwind_validation(state,memory,std::move(image));
}
void WindowsServices::configure_image_after_unwind_validation(GuestState& state, GuestMemory& memory, RuntimeImage image,bool initial_thread) {
    runtime_.image = std::move(image);
    // 主程式的相容性資訊此時已可讀，預載與稍後載入的 CRT 都採用這組初值。
    const auto previous_page=process_ansi_codepage();
    resolve_compat_version(memory);
    if(previous_page!=process_ansi_codepage())
        configure_runtime_arguments(memory,read_utf16(memory,command_line_address_,32767),command_line_address_.value);
    initialize_crt_version_data(memory);
    const auto program_ansi=runtime_allocate(memory,bytes_of(utf16_to_ansi(runtime_.image.path)));
    const auto program_wide=runtime_allocate(memory,utf16_bytes(runtime_.image.path));
    const auto program_bits=static_cast<std::uint8_t>(x86_?32:64);
    memory.store(GuestAddress{runtime_base_.value+detail::crt_pgmptr_offset},program_bits,program_ansi);
    memory.store(GuestAddress{runtime_base_.value+detail::crt_wpgmptr_offset},program_bits,program_wide);
    // Windows 的每個程序都已載入 ntdll、kernel32 與 kernelbase，與主程式匯入什麼無關；走訪 PEB 模組串列找它們的程式不檢查串列結尾。
    std::vector<std::uint64_t> builtins;
    for(const auto* name:{u"ntdll.dll",u"kernel32.dll",u"kernelbase.dll"})runtime_.main_dependencies.insert(load_module(memory,name,0,builtins));
    install_guard(memory,runtime_.image);
    if(initial_thread){
        memory.map(teb_base_, x86_?0x4000:GUEST_CRT_TEB_SIZE, read_write);
        initialize_activation_stack(memory,teb_base_.value);
    }
    memory.map(peb_base_, 0x1000, read_write);
    memory.store(GuestAddress{peb_base_.value+(x86_?KI_PEB32_SESSION:KI_PEB64_SESSION)},32,KI_INTERACTIVE_SESSION);
    const auto& api_sets=detail::api_set_namespace();
    const auto schema_bytes=(api_sets.size()+4095)&~std::size_t{4095};
    const auto schema=runtime_allocate(memory,api_sets,schema_bytes,4096);
    memory.protect(GuestAddress{schema},schema_bytes,permission(Access::Read));
    memory.store(GuestAddress{peb_base_.value+(x86_?0x38U:0x68U)},program_bits,schema);
    publish_loader_lock(memory,peb_base_.value,x86_,0,0);
    (void)process_debugger::self(memory,peb_base_,runtime_.network.external_io);
    if(initial_thread)memory.map(exception_base_, 16 * 8192, read_write);
    // 初始執行緒與 CreateThread 相同採 Windows 使用者執行緒的初始浮點狀態（x87 控制字 0x27F、MXCSR 0x1F80），
    // 而非 FNINIT 的 0x37F；CRT 之後的 _controlfp／_fpreset 照常覆寫。
    if(initial_thread){state.x87_control=0x027f;state.mxcsr=0x1f80;}
    if (x86_) {
        state.segments=thread_segments::x86;
        if(initial_thread){
        state.fs_base = teb_base_.value;
        memory.store(GuestAddress{teb_base_.value},32,UINT32_MAX);
        memory.store(GuestAddress{teb_base_.value+4},32,runtime_.image.stack_base+runtime_.image.stack_size);
        memory.store(GuestAddress{teb_base_.value+8},32,runtime_.image.stack_base);
        memory.store(GuestAddress{teb_base_.value+0x18},32,teb_base_.value);
        memory.store(GuestAddress{teb_base_.value+0x20},32,process_id()); memory.store(GuestAddress{teb_base_.value+0x24},32,1);
        memory.store(GuestAddress{teb_base_.value+0x30},32,peb_base_.value);
        }
        memory.store(GuestAddress{peb_base_.value+8},32,runtime_.image.base);
        memory.store(GuestAddress{peb_base_.value+0x18},32,process_heap);
        memory.store(GuestAddress{peb_base_.value+0xa4},32,windows_version_major);memory.store(GuestAddress{peb_base_.value+0xa8},32,windows_version_minor);
        memory.store(GuestAddress{peb_base_.value+0xac},16,windows_version_build);memory.store(GuestAddress{peb_base_.value+0xb0},32,2);
        if(initial_thread){
        const auto parameter_header=detail::ProcessParameterLayout::for_x86(true).header;
        const auto parameters=runtime_allocate(memory,{},parameter_header);
        memory.store(GuestAddress{peb_base_.value+0x10},32,parameters);
        memory.store(GuestAddress{parameters},32,parameter_header);memory.store(GuestAddress{parameters+4},32,parameter_header);memory.store(GuestAddress{parameters+8},32,1);
        for(unsigned i=0;i<3;++i)memory.store(GuestAddress{parameters+0x18+i*4},32,0x100+i);
        const auto unicode=[&](std::uint64_t offset,std::u16string_view text){const auto data=utf16_bytes(text);const auto buffer=runtime_allocate(memory,data);memory.store(GuestAddress{parameters+offset},16,data.size()-2);memory.store(GuestAddress{parameters+offset+2},16,data.size());memory.store(GuestAddress{parameters+offset+4},32,buffer);};
        unicode(0x24,runtime_.current_directory);unicode(0x38,runtime_.image.path);unicode(0x40,read_utf16(memory,command_line_address_));
        const auto vector=runtime_allocate(memory,{},64*4);memory.store(GuestAddress{teb_base_.value+0x2c},32,vector);
        memory.store(GuestAddress{teb_base_.value+0xf94},32,teb_base_.value+0x2000);
        if(runtime_.image.tls_index){
            const auto tls=runtime_allocate(memory,runtime_.image.tls_data,std::max<std::size_t>(1,runtime_.image.tls_data.size()+runtime_.image.tls_zero),runtime_.image.tls_alignment);
            memory.store(GuestAddress{runtime_.image.tls_index},32,0);memory.store(GuestAddress{vector},32,tls);
        }
        }
    } else {
    state.segments=thread_segments::x64;
    if(initial_thread){
    state.gs_base = teb_base_.value;
    memory.store(GuestAddress{teb_base_.value + 8}, 64, runtime_.image.stack_base + runtime_.image.stack_size);
    memory.store(GuestAddress{teb_base_.value + 16}, 64, runtime_.image.stack_base);
    memory.store(GuestAddress{teb_base_.value + 0x30}, 64, teb_base_.value);
    memory.store(GuestAddress{teb_base_.value + 0x40}, 64, process_id()); memory.store(GuestAddress{teb_base_.value + 0x48}, 64, 1);
    memory.store(GuestAddress{teb_base_.value + 0x60}, 64, peb_base_.value);
    }
    memory.store(GuestAddress{peb_base_.value + 0x10}, 64, runtime_.image.base);
    memory.store(GuestAddress{peb_base_.value + 0x30}, 64, process_heap); // ProcessHeap
    memory.store(GuestAddress{peb_base_.value + 0xb8}, 32, visible_processors(runtime_.processor_count,false).count()); // NumberOfProcessors（客體可見處理器數）
    // OSMajorVersion／OSMinorVersion／OSBuildNumber／OSPlatformId：PEB 維持真實版本（ntdll 的 RtlGetVersion 讀這裡）；
    // 依主程式清單回報的相容版本只套用在 kernel32 的 GetVersion／GetVersionEx／VerifyVersionInfo 與 CRT 版本變數。
    memory.store(GuestAddress{peb_base_.value + 0x118}, 32, windows_version_major);memory.store(GuestAddress{peb_base_.value + 0x11c}, 32, windows_version_minor);
    memory.store(GuestAddress{peb_base_.value + 0x120}, 16, windows_version_build);memory.store(GuestAddress{peb_base_.value + 0x124}, 32, 2);
    // RTL_USER_PROCESS_PARAMETERS64：供靜態 CRT 與原生 Win32 程式讀取程序資料。
    if(initial_thread){
    const auto parameter_header=detail::ProcessParameterLayout::for_x86(false).header;
    const auto parameters=runtime_allocate(memory,{},parameter_header);memory.store(GuestAddress{peb_base_.value+0x20},64,parameters);
    memory.store(GuestAddress{parameters},32,parameter_header);memory.store(GuestAddress{parameters+4},32,parameter_header);memory.store(GuestAddress{parameters+8},32,1);
    for(unsigned i=0;i<3;++i)memory.store(GuestAddress{parameters+0x20+i*8},64,0x100+i);
    const auto unicode=[&](std::uint64_t offset,std::u16string_view text){const auto data=utf16_bytes(text);const auto buffer=runtime_allocate(memory,data);memory.store(GuestAddress{parameters+offset},16,data.size()-2);memory.store(GuestAddress{parameters+offset+2},16,data.size());memory.store(GuestAddress{parameters+offset+8},64,buffer);};
    unicode(0x38,runtime_.current_directory);const auto argv=memory.load(GuestAddress{runtime_.wargv_cell},64);const auto image_name=memory.load(GuestAddress{argv},64);unicode(0x60,runtime_.image.path.empty()?(image_name?read_utf16(memory,GuestAddress{image_name}):std::u16string{}):runtime_.image.path);unicode(0x70,read_utf16(memory,command_line_address_));
    memory.store(GuestAddress{teb_base_.value + 0x1780}, 64, teb_base_.value + 0x2000);
    const auto tls_vector = runtime_allocate(memory, {}, 64 * 8);
    memory.store(GuestAddress{teb_base_.value + 0x58}, 64, tls_vector);
    if (runtime_.image.tls_index) {
        const auto tls = runtime_allocate(memory, runtime_.image.tls_data, std::max<std::size_t>(1, runtime_.image.tls_data.size() + runtime_.image.tls_zero),runtime_.image.tls_alignment);
        memory.store(GuestAddress{runtime_.image.tls_index}, 32, 0); memory.store(GuestAddress{tls_vector}, 64, tls);
    }
    }
    }
    initialize_process_activation_context(memory);
    if(initial_thread && replace_process_environment(memory,state,encode_guest_environment(runtime_.environment)))
        throw HostCallFault("程序環境區塊初始化失敗");
    awaiting_initial_thread_=!initial_thread;
    if(!initial_thread){
        if(runtime_.image.tls_index)memory.store(GuestAddress{runtime_.image.tls_index},32,0);
        threads_.current=0;return;
    }
    if (!runtime_.image.tls_callbacks.empty()) state.rip = startup_entry_;
    GuestThread main_thread; main_thread.affinity=runtime_.process_affinity; main_thread.context = state; main_thread.teb = teb_base_.value;
    main_thread.exception_area = exception_base_.value; main_thread.stack_base = runtime_.image.stack_base;
    main_thread.stack_size = runtime_.image.stack_size; main_thread.errno_cell = runtime_.errno_cell; main_thread.entry=runtime_.image.entry;
    register_thread_stack_memory(memory,main_thread.stack_base,main_thread.stack_size);
    initialize_stack_guard(memory,main_thread.stack_base,main_thread.stack_size,main_thread.stack_guard);
    memory.store(GuestAddress{main_thread.teb+(x86_?8U:16U)},x86_?32:64,main_thread.stack_guard.limit(main_thread.stack_base));
    threads_.items.emplace(1, std::move(main_thread));
    sync_crt_thread_state(memory,1);
    sync_fls_mirror(memory, teb_base_.value, threads_.items.at(1).fls_values);
}
namespace {
// 小物件觸及的 4 KiB 頁（最多兩頁）；與一般配置／釋放的 edge 計算一致。
std::array<std::uint64_t,2> heap_block_pages(std::uint64_t address,std::size_t size,unsigned& count){
    constexpr std::uint64_t page=GuestMemory::guest_page_size,mask=page-1;
    std::array<std::uint64_t,2> pages{};count=0;const auto end=address+size;
    if((address&mask) || size<page)pages[count++]=address&~mask;
    if((end&mask) && (!count || pages[0]!=(end&~mask)))pages[count++]=end&~mask;
    return pages;
}
}
namespace detail {
// 大區塊的配置／釋放結果（只由協調者更新；X64ARM_SERVICE_COUNTS 傾印時列出）。
HeapLargeStats& heap_large_stats() noexcept {static HeapLargeStats value;return value;}
}
std::uint64_t WindowsServices::allocate_heap(GuestMemory& memory, std::uint64_t requested, std::uint64_t heap, bool exact) {
    // worker 上的 D3D11 服務只持共用映射鎖，不可改動 heap（見 graphics_worker_service）。
    if(graphics_local())throw HostCallFault("worker 上的 D3D11 服務不可配置 heap");
    const auto fail=[&](const char* reason)->std::uint64_t {
        if(std::getenv("X64ARM_TRACE_HEAP_FAILURES"))std::fprintf(stderr,"heap_failure pid=%u reason=%s requested=%llu objects=%zu remaining=%zu next=0x%llx\n",process_id(),reason,static_cast<unsigned long long>(requested),allocations_.size(),memory.remaining_capacity(),static_cast<unsigned long long>(next_allocation_));
        return 0;
    };
    if (requested > memory.limit())return fail("request_limit");
    if(!runtime_.next_heap_generation || runtime_.next_heap_generation>=UINT64_C(0x8000000000000000))return fail("generation_limit");
    // growable heap 依可用記憶體與位址空間配置；存活物件數不是 Windows heap 的固定上限。
    const auto logical = static_cast<std::size_t>((std::max(UINT64_C(1), requested) + 15) & ~UINT64_C(15));
    const auto limit=user_address_limit();
    if (logical >= limit) return fail("address_limit");
    // 可成長 heap 的大區塊依級距取整（見 heap_large_class）：以下搜尋、映射與用量都以取整後的大小進行，最後才登錄要求的大小。
    static const bool classes=[]{const auto* value=std::getenv("X64ARM_HEAP_LARGE_CLASSES");const auto* large=std::getenv("X64ARM_HEAP_LARGE_QUICK");
        return (!value || std::string_view(value)!="0") && (!large || std::string_view(large)!="0");}();
    const bool growable=heap==process_heap || [&]{const auto owner=runtime_.private_heaps.find(heap);return owner!=runtime_.private_heaps.end() && !owner->second.first;}();
    const auto size=classes && !exact && !x86_ && growable?heap_large_class(logical):logical;
    const auto settle=[&](std::uint64_t address){
        if(size!=logical){heap_slack_.emplace(address,static_cast<std::uint32_t>(size-logical));allocations_.at(address)=logical;}
        return address;
    };
    auto& large_stats=detail::heap_large_stats();if(size>=heap_large_quick_min)++(size>heap_large_quick_max_x64?large_stats.huge:large_stats.requests);
    // 一般配置失敗前先歸還快速清單，讓保留的頁面與空洞也能參與搜尋。
    const auto reclaim=[&]{if(heap_quick_blocks_.empty())return false;flush_heap_quick(memory);return true;};
    if(heap!=process_heap){
        const auto owner=runtime_.private_heaps.find(heap);if(owner==runtime_.private_heaps.end())return fail("heap_handle");
        if(owner->second.first && size>owner->second.first-owner->second.second)return fail("heap_capacity");
    }
    // 同一 heap、同級距的已釋放小物件直接重用：頁面參照仍保留，重新登錄為存活物件（私有 heap 另加回擁有者與用量）
    // 並依既有語義清零。
    if(size<=heap_quick_classes*16)if(const auto bins=heap_quick_bins_.find(heap);bins!=heap_quick_bins_.end()){
        auto& list=bins->second.lists[size/16-1];
        while(!list.empty()){
            const auto address=list.back();list.pop_back();
            const auto quick=heap_quick_blocks_.find(address);
            if(quick==heap_quick_blocks_.end() || quick->second.size!=size || quick->second.heap!=heap)throw HostCallFault("heap 快速重用清單不一致");
            heap_quick_blocks_.erase(quick);
            unsigned page_count=0;const auto pages=heap_block_pages(address,size,page_count);
            for(unsigned i=0;i<page_count;++i){const auto entry=heap_quick_pages_.find(pages[i]);if(entry==heap_quick_pages_.end() || !entry->second)throw HostCallFault("heap 快速重用頁計數不一致");if(!--entry->second)heap_quick_pages_.erase(entry);}
            const auto [entry,inserted]=allocations_.emplace(address,size);
            if(!inserted)throw HostCallFault("heap 快速重用區塊與存活物件重疊");
            if(heap!=process_heap){runtime_.heap_owners.emplace(address,heap);runtime_.private_heaps.at(heap).second+=size;}
            static constexpr std::array<std::uint8_t,heap_quick_classes*16> zero{};
            try{
                memory.write(GuestAddress{address},std::span(zero).first(size));
                runtime_.heap_generations.emplace(address,runtime_.next_heap_generation++);
                return address;
            }catch(const MemoryFault&){
                // 客體改過該頁保護或解除映射：交回一般釋放流程處理頁面參照與用量，改用其他區塊或一般配置。
                (void)release_heap_block(memory,entry);
            }
        }
    }
    // 大區塊清單：同一 heap、同大小的已釋放區塊保留了映射，直接重用並清零（不改映射）。
    if(size>heap_quick_classes*16 && size<=(x86_?heap_large_quick_max_x86:heap_large_quick_max_x64))if(const auto bins=heap_quick_bins_.find(heap);bins!=heap_quick_bins_.end()){
        for(auto list=bins->second.large.find(size);list!=bins->second.large.end() && !list->second.empty();list=bins->second.large.find(size)){
            const auto address=list->second.back();list->second.pop_back();bins->second.large_bytes-=size;
            if(list->second.empty())bins->second.large.erase(list);
            const auto quick=heap_quick_blocks_.find(address);
            if(quick==heap_quick_blocks_.end() || quick->second.size!=size || quick->second.heap!=heap)throw HostCallFault("heap 大區塊清單不一致");
            bins->second.large_age.erase(quick->second.age);heap_quick_blocks_.erase(quick);
            unsigned page_count=0;const auto pages=heap_block_pages(address,size,page_count);
            for(unsigned i=0;i<page_count;++i){const auto entry=heap_quick_pages_.find(pages[i]);if(entry==heap_quick_pages_.end() || !entry->second)throw HostCallFault("heap 大區塊頁計數不一致");if(!--entry->second)heap_quick_pages_.erase(entry);}
            const auto [entry,inserted]=allocations_.emplace(address,size);
            if(!inserted)throw HostCallFault("heap 大區塊與存活物件重疊");
            if(heap!=process_heap){runtime_.heap_owners.emplace(address,heap);runtime_.private_heaps.at(heap).second+=size;}
            try{
                memory.fill(GuestAddress{address},0,logical);
                runtime_.heap_generations.emplace(address,runtime_.next_heap_generation++);
                ++large_stats.reused;return settle(address);
            }catch(const MemoryFault&){
                (void)release_heap_block(memory,entry);
            }
        }
    }
    // 以下會搜尋位址並映射新頁：狀態寫鎖（heap_state_only 預檢）期間不可改映射，交回完整路徑重做（尚未改動任何表格）。
    if(detail::heap_state_writer_active())throw HostCallFault("heap 狀態寫鎖路徑需要映射新頁");
    constexpr std::uint64_t page=GuestMemory::guest_page_size,mask=page-1;
    const auto find_space=[&](std::uint64_t start,std::uint64_t stop)->std::uint64_t {
      auto address=start;
      while(address<stop && size<=stop-address){
        const auto begin=address&~mask,end=(address+size+mask)&~mask;
        std::uint64_t conflict_end=0;
        auto object=allocations_.upper_bound(address);
        if(object!=allocations_.begin()){
            const auto previous=std::prev(object);
            if(const auto stop_at=previous->first+heap_extent(previous->first,previous->second);stop_at>address)conflict_end=stop_at;
        }
        if(!conflict_end && object!=allocations_.end() && object->first<address+size)conflict_end=object->first+heap_extent(object->first,object->second);
        if(!conflict_end && !heap_quick_blocks_.empty()){
            const auto quick=heap_quick_blocks_.upper_bound(address);
            if(quick!=heap_quick_blocks_.begin()){const auto previous=std::prev(quick);if(previous->first+previous->second.size>address)conflict_end=previous->first+previous->second.size;}
            if(!conflict_end && quick!=heap_quick_blocks_.end() && quick->first<address+size)conflict_end=quick->first+quick->second.size;
        }
        // VirtualAlloc 的 MEM_RESERVE 尚無 backing，也不可被 heap 偷用。
        auto reserved=runtime_.virtual_regions.upper_bound(begin);
        if(!conflict_end && reserved!=runtime_.virtual_regions.begin()){
            const auto previous=std::prev(reserved);
            if(previous->first+previous->second.size>begin)conflict_end=previous->first+previous->second.size;
        }
        if(!conflict_end && reserved!=runtime_.virtual_regions.end() && reserved->first<end)conflict_end=reserved->first+reserved->second.size;
        if(!conflict_end){
            auto mapping=memory.query(GuestAddress{begin});if(!mapping)mapping=memory.next_mapping(GuestAddress{begin});
            while(mapping && mapping->base.value<end){
                // 回收區間的左右邊界都可能與存活物件共頁；完整頁、外部映射及改過保護的頁仍不可重用。
                const auto base=mapping->base.value;
                const bool edge=(base==begin && ((address&mask) || size<page)) || ((address+size)&mask && base==((address+size)&~mask));
                const bool heap_edge=edge && mapping->size==page && mapping->permissions==read_write && runtime_.heap_pages.contains(base);
                if(!heap_edge){conflict_end=base+mapping->size;break;}
                mapping=memory.next_mapping(GuestAddress{mapping->base.value+mapping->size});
            }
        }
        if(!conflict_end)return address;
        if(conflict_end>=stop)return 0;
        address=(conflict_end+mask)&~mask;
      }
      return 0;
    };
    std::uint64_t address=0;
    for(auto entry=free_heap_sizes_.lower_bound({size,0});entry!=free_heap_sizes_.end();++entry){
        address=find_space(entry->second,entry->second+entry->first);
        if(address)break;
    }
    if(!address)address=find_space(next_allocation_,limit);
    // heap、VirtualAlloc、section view 與載入器共用位址空間；固定區間或單向 cursor
    // 不得在仍有可用空洞時回報 OOM。回繞後仍逐一避開映射、保留區及存活物件。
    if(!address)address=find_space(UINT64_C(0x10000),limit);
    if(!address){if(reclaim())return allocate_heap(memory,requested,heap,exact);if(size!=logical)return allocate_heap(memory,requested,heap,true);return fail("address_limit");}
    const auto end=address+size,full_begin=(address+mask)&~mask,full_end=end&~mask;
    const auto full_size=full_end>full_begin?static_cast<std::size_t>(full_end-full_begin):0;
    std::array<std::uint64_t,2> edges{};unsigned count=0;
    if((address&mask) || size<page)edges[count++]=address&~mask;
    if((end&mask) && (!count || edges[0]!=(end&~mask)))edges[count++]=end&~mask;
    std::size_t required=full_size;for(unsigned i=0;i<count;++i)if(!runtime_.heap_pages.contains(edges[i]))required+=page;
    if(required>memory.remaining_capacity()){if(reclaim())return allocate_heap(memory,requested,heap,exact);if(size!=logical)return allocate_heap(memory,requested,heap,true);return fail("committed_limit");}
    if(full_size && !memory.range_available(GuestAddress{full_begin},full_size))return fail("range_collision");
    for(unsigned i=0;i<count;++i)if(!runtime_.heap_pages.contains(edges[i]) && !memory.range_available(GuestAddress{edges[i]},page))return fail("page_collision");
    std::array<bool,2> added{},mapped{};bool full_mapped=false,registered=false;
    std::vector<decltype(free_heap_blocks_)::node_type> reused_nodes;
    std::vector<decltype(free_heap_sizes_)::node_type> reused_sizes;
    std::array<std::uint64_t,2> fragments{};unsigned fragment_count=0;
    const auto add_fragment=[&](std::uint64_t begin,std::size_t bytes){
        const auto [entry,inserted]=free_heap_blocks_.emplace(begin,bytes);
        if(!inserted)throw HostCallFault("heap 分割區間重複");
        try{free_heap_sizes_.emplace(bytes,begin);}catch(...){free_heap_blocks_.erase(entry);throw;}
        fragments[fragment_count++]=begin;
    };
    try {
        // 全域搜尋可能跨過多個已釋放物件與已解除的外部保留區；一併扣除所有
        // 相交回收區間，避免舊 free-list 節點日後與新物件重疊。
        auto range_begin=free_heap_blocks_.upper_bound(address);
        if(range_begin!=free_heap_blocks_.begin()){const auto before=std::prev(range_begin);if(before->first+before->second>address)range_begin=before;}
        auto range_end=range_begin;while(range_end!=free_heap_blocks_.end() && range_end->first<end)++range_end;
        reused_nodes.reserve(static_cast<std::size_t>(std::distance(range_begin,range_end)));
        reused_sizes.reserve(reused_nodes.capacity());
        while(range_begin!=range_end){
            auto node=free_heap_blocks_.extract(range_begin++);
            const auto original_begin=node.key(),original_end=original_begin+node.mapped();
            reused_sizes.push_back(free_heap_sizes_.extract({node.mapped(),original_begin}));
            reused_nodes.push_back(std::move(node));
            if(address>original_begin)add_fragment(original_begin,static_cast<std::size_t>(address-original_begin));
            if(end+16<original_end)add_fragment(end+16,static_cast<std::size_t>(original_end-end-16));
        }
        const auto [allocation_entry,allocation_inserted]=allocations_.emplace(address,size);(void)allocation_entry;
        if(!allocation_inserted)throw HostCallFault("heap 回收區間與存活物件重疊");registered=true;
        runtime_.heap_generations.emplace(address,runtime_.next_heap_generation++);
        if(heap!=process_heap)runtime_.heap_owners.emplace(address,heap);
        for(unsigned i=0;i<count;++i){
            auto [entry,inserted]=runtime_.heap_pages.try_emplace(edges[i],0);(void)entry;added[i]=inserted;
            if(inserted){memory.map(GuestAddress{edges[i]},page,read_write);mapped[i]=true;}
        }
        if(full_size){memory.map(GuestAddress{full_begin},full_size,read_write);full_mapped=true;}
        // 保留既有配置的 zero-fill 行為；只需清除已存在共頁的新物件區間。
        static constexpr std::array<std::uint8_t,page> zero{};
        for(unsigned i=0;i<count;++i)if(!added[i]){
            const auto first=std::max(address,edges[i]),last=std::min(end,edges[i]+page);
            memory.write(GuestAddress{first},std::span(zero).first(static_cast<std::size_t>(last-first)));
        }
    } catch (...) {
        if(full_mapped)memory.unmap(GuestAddress{full_begin},full_size);
        for(unsigned i=0;i<count;++i)if(added[i]){if(mapped[i])memory.unmap(GuestAddress{edges[i]},page);runtime_.heap_pages.erase(edges[i]);}
        if(registered)allocations_.erase(address);runtime_.heap_owners.erase(address);runtime_.heap_generations.erase(address);
        for(unsigned i=0;i<fragment_count;++i){const auto fragment=free_heap_blocks_.find(fragments[i]);free_heap_sizes_.erase({fragment->second,fragment->first});free_heap_blocks_.erase(fragment);}
        for(auto& node:reused_nodes)free_heap_blocks_.insert(std::move(node));
        for(auto& node:reused_sizes)free_heap_sizes_.insert(std::move(node));
        try{throw;}catch(const std::bad_alloc&){return fail("host_allocation");}catch(...){throw;}
    }
    for(unsigned i=0;i<count;++i)++runtime_.heap_pages.at(edges[i]);
    if(heap!=process_heap)runtime_.private_heaps.at(heap).second+=size;
    next_allocation_=std::max(next_allocation_,end+16);
    return settle(address);
}
std::uint64_t WindowsServices::reallocate_heap(GuestMemory& memory,std::uint64_t address,std::uint64_t requested,const GuestState& state) {
    const auto source=allocations_.find(address);
    if(source==allocations_.end())throw HostCallFault("重配收到非配置起始地址");
    const auto owner=runtime_.heap_owners.find(address);const auto heap=owner==runtime_.heap_owners.end()?process_heap:owner->second;
    if(requested>memory.limit())return 0;
    if(heap!=process_heap){const auto& limits=runtime_.private_heaps.at(heap);const auto rounded=(std::max(UINT64_C(1),requested)+15)&~UINT64_C(15);if(limits.first && rounded>limits.first-(limits.second-source->second))return 0;}
    const auto count=static_cast<std::size_t>(std::min<std::uint64_t>(source->second,requested));
    const bool exact=heap!=process_heap && runtime_.private_heaps.at(heap).first!=0;
    const auto replacement=allocate_heap(memory,requested,process_heap,exact);if(!replacement)return 0;
    try {
        // 不為舊物件另配同等大小的宿主暫存，且只在所有資料複製成功後釋放舊塊。
        // read 成功後才使用該 span；毋須為每次 realloc 預先清零整個暫存。
        std::array<std::uint8_t,65536> buffer;
        for(std::size_t offset=0;offset<count;) {
            const auto bytes=std::span(buffer).first(std::min(buffer.size(),count-offset));
            memory.read(GuestAddress{address+offset},bytes);memory.write(GuestAddress{replacement+offset},bytes);
            offset+=bytes.size();
        }
        (void)free_heap(memory,address,state);
    } catch(const std::bad_alloc&) {(void)free_heap(memory,replacement,state);return 0;}
      catch(...) {(void)free_heap(memory,replacement,state);throw;}
    if(heap!=process_heap){runtime_.heap_owners[replacement]=heap;runtime_.private_heaps.at(heap).second+=heap_extent(replacement,allocations_.at(replacement));}
    return replacement;
}
namespace {
// 與 guest_scalar_math_x64.s 共用：4 KiB 內保留 16-byte 級距，
// 其後以 256-byte 級距到 64 KiB；含對齊標頭的 497 個串列頭仍容納於原狀態頁。
using namespace detail::guest_heap_layout;
static_assert(guest_heap_class(guest_heap_limit+guest_heap_aligned_header)*8+0x40+8<=GuestMemory::guest_page_size,"配置區串列頭須容納於狀態頁");
static_assert(GUEST_CRT_TABLE_OFFSET+1024<=guest_heap_cache_offset && guest_heap_cache_offset+(guest_heap_cache_classes+1)*8<=guest_heap_cache_count_offset &&
              guest_heap_cache_count_offset+guest_heap_cache_classes+1<=GUEST_CRT_ERRNO_OFFSET,"每執行緒級距快取須位於 TEB CRT 私有頁的空白區");
std::uint64_t guest_heap_request_limit() {
    static const bool medium=[] {const auto* setting=std::getenv("X64ARM_GUEST_HEAP_MEDIUM");
        return !setting || std::string_view(setting)!="0";}();
    return medium?guest_heap_limit:guest_heap_small_limit;
}
std::uint64_t guest_heap_aligned_limit() {
    static const bool wide=[] {const auto* setting=std::getenv("X64ARM_GUEST_ALIGNED_HEAP_WIDE");
        return !setting || std::string_view(setting)!="0";}();
    return wide?UINT64_C(4096):guest_heap_aligned_header;
}
// callback 區的頁面偏移：0x80000 記憶體常式、0x81000 純量 CRT 常式、0x82000 執行緒常式、0x8b000 I/O、
// 0x8c000 配置區狀態、0x8d000 CFG 常式、0x8e000–0x95fff CFG 表、0x96000 locale 鎖狀態。
constexpr std::uint64_t guest_heap_state_page_offset=0x8c000,guest_locale_lock_page_offset=0x96000;
bool guest_locale_lock_enabled(){
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_GUEST_LOCALE_LOCK");return !setting || std::string_view(setting)!="0";}();
    return enabled;
}
bool guest_heap_enabled(){
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_GUEST_HEAP");return !setting || std::string_view(setting)!="0";}();
    return enabled;
}
std::uint64_t guest_heap_block_size_impl(GuestMemory& memory,std::uint64_t address) {
    const auto chunk=address&~(guest_heap_chunk-1);
    const auto magic=memory.load(GuestAddress{chunk},64);
    if(magic!=guest_heap_magic){
        // 只在既有拒絕分支保存實際比較值；不重讀 magic，也不修改客體或放寬完整性檢查。
        std::ostringstream detail;detail<<"配置區指標不屬於任何 chunk address=0x"<<std::hex<<address
            <<" chunk=0x"<<chunk<<" magic=0x"<<magic;
        try {for(unsigned offset=8;offset<guest_heap_header;offset+=8)
            detail<<" header+0x"<<offset<<"=0x"<<memory.load(GuestAddress{chunk+offset},64);}
        catch(const MemoryFault&){detail<<" header_unreadable";}
        detail<<" native_mmu_pending="<<memory.native_mmu_update_pending()
            <<" borrow_generation=0x"<<memory.native_borrow_generation();
        if(std::getenv("X64ARM_TRACE_FAULT_VIEWS")){
            detail<<'\n';
            x64arm::detail::trace_fault_memory_views(detail,memory,GuestAddress{address},"heap_chunk_header");
        }
        throw HostCallFault(detail.str());
    }
    const auto cls=memory.load(GuestAddress{chunk+8},64),block=memory.load(GuestAddress{chunk+16},64);
    if(!valid_block(address,cls,block))throw HostCallFault("配置區指標不是區塊起點");
    return block;
}
AlignedAllocation guest_heap_aligned_allocation(GuestMemory& memory,std::uint64_t address) {
    if(address<guest_heap_aligned_header || (address&(guest_heap_aligned_header-1)))
        throw HostCallFault("對齊配置標頭不符");
    const auto packed=memory.load(GuestAddress{address-8},64);
    const auto alignment=packed&UINT64_C(0xffffffff),extra=packed>>32;
    const auto max_alignment=guest_heap_aligned_limit();
    const auto effective=std::max<std::uint64_t>(guest_heap_aligned_header,alignment);
    if(!alignment || alignment>max_alignment || (alignment&(alignment-1)) || (address&(alignment-1)) ||
       (extra&(guest_heap_aligned_header-1)) || extra>=effective || address<guest_heap_aligned_header+extra)
        throw HostCallFault("對齊配置標頭不符");
    const auto base=address-guest_heap_aligned_header-extra;
    if((base&~(guest_heap_chunk-1))!=(address&~(guest_heap_chunk-1)) ||
       ((base+guest_heap_aligned_header+effective-1)&~(effective-1))!=address)
        throw HostCallFault("對齊配置標頭不符");
    const auto block=guest_heap_block_size_impl(memory,base);
    const auto size=memory.load(GuestAddress{address-guest_heap_aligned_header},64);
    const auto overhead=address-base;
    if(block<=overhead || size>block-overhead)
        throw HostCallFault("對齊配置標頭不符");
    return {base,size,alignment,0};
}
}
namespace {
bool guest_heap_x86_requested(){
    // PE32 的 process heap 小型配置改用同一套 chunk 級距配置區（微基準每次 HeapAlloc／HeapFree 約 630→110 ns）；
    // X64ARM_GUEST_HEAP_X86=0 停用，恢復一般 heap。
    static const bool enabled=[] {const auto* setting=std::getenv("X64ARM_GUEST_HEAP_X86");return !setting || std::string_view(setting)!="0";}();
    return enabled;
}
}
std::uint64_t WindowsServices::guest_heap_reserve_chunk(GuestMemory& memory) {
    // x86 不預留大段位址：每次只找一段 256 KiB 對齊、未映射、未保留的位址，登錄後才映射；
    // heap、VirtualAlloc 與載入器都會避開 virtual_regions 與既有映射。
    const auto limit=std::min<std::uint64_t>(user_address_limit(),UINT64_C(1)<<32);
    const auto search=[&](std::uint64_t from)->std::uint64_t {
        for(auto base=(from+guest_heap_chunk-1)&~(guest_heap_chunk-1);base+guest_heap_chunk<=limit;base+=guest_heap_chunk){
            if(!memory.range_available(GuestAddress{base},guest_heap_chunk))continue;
            auto region=runtime_.virtual_regions.upper_bound(base+guest_heap_chunk-1);
            if(region!=runtime_.virtual_regions.begin() && std::prev(region)->first+std::prev(region)->second.size>base)continue;
            return base;
        }
        return 0;
    };
    auto base=search(guest_heap_next_);
    if(!base && guest_heap_next_>UINT64_C(0x10000))base=search(UINT64_C(0x10000));
    if(!base)return 0;
    runtime_.virtual_regions.emplace(base,VirtualRegion{guest_heap_chunk,4U});
    guest_heap_chunk_bits_[base>>24]|=UINT64_C(1)<<((base>>18)&63U);
    ++guest_heap_chunk_generation_;
    guest_heap_next_=base+guest_heap_chunk;
    return base;
}
bool WindowsServices::guest_heap_setup(GuestMemory& memory) {
    if(!guest_heap_enabled() || guest_heap_base_ || guest_heap_chunked_)return false;
    guest_heap_deferred_.resize(guest_heap_class(guest_heap_limit+guest_heap_aligned_header)+1);
    if(x86_){
        if(!guest_heap_x86_requested())return false;
        const auto state=GuestAddress{callback_return_.value+guest_heap_state_page_offset};
        if(!memory.range_available(state,GuestMemory::guest_page_size))return false;
        // x86 沒有客體常式：狀態頁只存鎖與各級距串列頭；+24 為請求上限，與 x64 相同位置。
        std::vector<std::uint8_t> page(GuestMemory::guest_page_size,0);
        for(unsigned n=0;n<8;++n)page[24+n]=static_cast<std::uint8_t>(guest_heap_small_limit>>(8*n));
        memory.map(state,GuestMemory::guest_page_size,read_write,page);
        guest_heap_state_=state;guest_heap_chunked_=true;guest_heap_next_=runtime_.next_virtual;
        ++guest_heap_topology_generation_;
        return true;
    }
    // 保留一段客體視窗內未映射、未保留的位址；以 virtual_regions 登錄，heap 與 VirtualAlloc 不會再使用。
    const auto limit=std::min<std::uint64_t>(user_address_limit(),GuestMemory::native_mmu_window);
    for(auto base=UINT64_C(0x1000000000);base+guest_heap_reservation<=limit;base+=guest_heap_reservation){
        if(!memory.range_available(GuestAddress{base},guest_heap_reservation))continue;
        auto region=runtime_.virtual_regions.upper_bound(base+guest_heap_reservation-1);
        if(region!=runtime_.virtual_regions.begin() && std::prev(region)->first+std::prev(region)->second.size>base)continue;
        const auto state=GuestAddress{callback_return_.value+guest_heap_state_page_offset};
        std::vector<std::uint8_t> page(GuestMemory::guest_page_size,0);
        const auto put=[&](unsigned at,std::uint64_t value){for(unsigned n=0;n<8;++n)page[at+n]=static_cast<std::uint8_t>(value>>(8*n));};
        put(8,base);put(16,0);put(24,guest_heap_request_limit()); // +16 已建立長度，隨補充增加；+36 為對齊遮罩上限
        const auto align_mask=static_cast<std::uint32_t>(guest_heap_aligned_limit()-1);
        for(unsigned n=0;n<4;++n)page[36+n]=static_cast<std::uint8_t>(align_mask>>(8*n));
        memory.map(state,GuestMemory::guest_page_size,read_write,page);
        runtime_.virtual_regions.emplace(base,VirtualRegion{guest_heap_reservation,4U});
        guest_heap_state_=state;guest_heap_base_=base;guest_heap_size_=guest_heap_reservation;guest_heap_next_=base;
        return true;
    }
    return false;
}
bool WindowsServices::guest_locale_lock_setup(GuestMemory& memory) {
    // locale 鎖狀態格：+0 擁有者公開執行緒編號、+4 遞迴次數、+8 宿主等待者數；客體常式與服務共用此唯一狀態。
    if(!guest_locale_lock_enabled() || x86_)return false;
    if(guest_locale_lock_state_.value)return true;
    const auto state=GuestAddress{callback_return_.value+guest_locale_lock_page_offset};
    memory.map(state,GuestMemory::guest_page_size,read_write,std::vector<std::uint8_t>(GuestMemory::guest_page_size,0));
    guest_locale_lock_state_=state;return true;
}
namespace {
// 依 WindowsServices 個體分開，只由協調者管理。worker 仍只從已發布的串列配置。
// 首次使用一個級距時先建立一小段空閒鏈。用盡才串接其餘節點，同級距後續的
// chunk 一律完整初始化，避免密集配置反覆進入協調者。未串接的尾段仍是空閒空間。
struct GuestHeapChunks {
    static constexpr auto classes=guest_heap_class(guest_heap_limit+guest_heap_aligned_header)+1;
    struct FirstChunk {
        std::uint64_t tail{};
        bool created{};
        bool excludes(std::uint64_t address)const{
            return tail && address>=tail && ((address^tail)<guest_heap_chunk);
        }
    };
    using Levels=std::array<FirstChunk,classes>;
    std::vector<std::uint64_t> holes;
    std::unordered_map<std::uint64_t,Levels> first;
    const Levels* levels(std::uint64_t owner)const{
        const auto i=first.find(owner);
        return i==first.end()?nullptr:&i->second;
    }
};
bool guest_heap_lazy_fill(){
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_GUEST_HEAP_LAZY_FILL");
        return !value || std::string_view(value)!="0";}();
    return enabled;
}
std::mutex guest_heap_holes_mutex;
std::unordered_map<const void*,GuestHeapChunks> guest_heap_holes_table;
GuestHeapChunks& guest_heap_chunks(const void* owner){
    std::lock_guard lock(guest_heap_holes_mutex);return guest_heap_holes_table[owner];
}
}
void guest_heap_holes_forget(const void* owner){std::lock_guard lock(guest_heap_holes_mutex);guest_heap_holes_table.erase(owner);}
std::uint64_t WindowsServices::guest_heap_allocate(GuestMemory& memory, std::uint64_t size, std::uint64_t heap) {
    // 宿主補充器另容納對齊標頭；客體常式仍依狀態頁上的 payload 上限判斷。
    // x86 只收 4 KiB 內的級距，限制 32 位元位址空間中各級距 chunk 的總占用。
    const auto request_limit=guest_heap_chunked_?guest_heap_small_limit:guest_heap_request_limit();
    if((!guest_heap_base_ && !guest_heap_chunked_) || size>request_limit+guest_heap_aligned_header)return 0;
    const auto cls=guest_heap_class(size),block=guest_heap_class_size(cls);
    // 新 chunk：標頭（+24 擁有者，process heap 為 0）與空閒鏈都完成後才發布；第一個區塊直接回傳，其餘成為級距串列。
    const auto fill=[&](std::uint64_t owner)->std::uint64_t {
        // x86 的常駐 heap 配方與 worker 以全停時借出的 chunk 表辨識區塊：協調者本地服務（其他 worker 仍在執行）不建立新 chunk，
        // 在改動任何表格前拒絕，由完整路徑於一致邊界補充。
        if(local_plain_service_ && guest_heap_chunked_)throw LocalServiceRefused{};
        auto& chunks=guest_heap_chunks(this);
        // 小型級距有大量鏈結可延後。中型級距在首批只能容納少數物件，
        // 過早回到宿主補充會拖慢密集配置，維持原先一次串接的流程。
        auto* first=block<=guest_heap_small_limit && guest_heap_lazy_fill()?&chunks.first[owner][cls]:nullptr;
        const auto count=(guest_heap_chunk-guest_heap_header)/block;
        if(first && first->tail){
            // 先用已提交的尾段，即使剩餘容量不夠再映射整個 chunk 也可繼續配置。
            const auto start=first->tail,base=start&~(guest_heap_chunk-1);
            if(memory.load(GuestAddress{base},64)!=guest_heap_magic ||
               memory.load(GuestAddress{base+8},64)!=cls || memory.load(GuestAddress{base+16},64)!=block ||
               memory.load(GuestAddress{base+24},64)!=owner || !valid_block(start,cls,block))
                throw HostCallFault("配置區待補充的級距或擁有者不符");
            const auto end=base+guest_heap_header+count*block;
            // 重新借用，不能跨呼叫留住宿主指標。若權限或 backing 已分割，沿用客體的逐筆檢查。
            auto bytes=memory.native_private_span(GuestAddress{start},end-start,permission(Access::Write));
            for(auto at=start;at<end;at+=block){
                const std::uint64_t next=at+block<end?at+block:0;
                if(bytes.empty())memory.store(GuestAddress{at},64,next);
                else std::memcpy(bytes.data()+(at-start),&next,sizeof next);
            }
            first->tail=0;
            return start;
        }
        if(memory.remaining_capacity()<guest_heap_chunk)return 0;
        std::uint64_t chunk=0;
        bool reused=false;
        if(guest_heap_chunked_)chunk=guest_heap_reserve_chunk(memory);
        // x64：已銷毀私有 heap 在連續範圍內留下的空洞先重用（範圍長度不變）；空洞只由 guest_heap_destroy 產生。
        else if(auto& holes=chunks.holes;!holes.empty()){
            while(!holes.empty() && !chunk){const auto hole=holes.back();holes.pop_back();
                if(memory.range_available(GuestAddress{hole},guest_heap_chunk)){chunk=hole;reused=true;}}
        }
        // x64 預留區內若已有其他映射，視為配置區用盡（回退一般 heap）：配置區只涵蓋自起點連續建立的 chunk，
        // 客體常式與 guest_heap_contains 的範圍檢查才不會碰到外來映射。
        if(!chunk && !guest_heap_chunked_ && guest_heap_next_+guest_heap_chunk<=guest_heap_base_+guest_heap_size_ &&
           memory.range_available(GuestAddress{guest_heap_next_},guest_heap_chunk))chunk=guest_heap_next_;
        if(!chunk)return 0;
        // 新的私人映射已清零，尾節點、保留欄位及 payload 不必再寫一遍。只在補充器持有映射權時借用，
        // 發布串列頭及設定標頭保護前即終止借用。診斷對照和不能借用的映射使用相同的位元組配置。
        auto linked=count;
        const auto initialize=[&](std::span<std::uint8_t> image){
            const auto put=[&](std::uint64_t at,std::uint64_t value){
                for(unsigned n=0;n<8;++n)image[at+n]=static_cast<std::uint8_t>(value>>(8*n));
            };
            put(0,guest_heap_magic);put(8,cls);put(16,block);put(24,owner);
            for(std::uint64_t i=0;i+1<linked;++i)put(guest_heap_header+i*block,chunk+guest_heap_header+(i+1)*block);
        };
        static const bool in_place=[] {const auto* value=std::getenv("X64ARM_GUEST_HEAP_IN_PLACE");
            return !value || std::string_view(value)!="0";}();
        if(in_place){
            memory.map(GuestAddress{chunk},guest_heap_chunk,read_write);
            if(auto span=memory.native_private_span(GuestAddress{chunk},guest_heap_chunk,permission(Access::Write));!span.empty()){
                if(first && !first->created)
                    linked=std::clamp((UINT64_C(32768)-guest_heap_header)/block,UINT64_C(1),count);
                initialize(span);
            }else try{
                std::vector<std::uint8_t> image(guest_heap_chunk,0);
                initialize(image);
                memory.write(GuestAddress{chunk},image);
            }catch(...){
                memory.unmap(GuestAddress{chunk},guest_heap_chunk);
                throw;
            }
        }else{
            std::vector<std::uint8_t> image(guest_heap_chunk,0);
            initialize(image);
            memory.map(GuestAddress{chunk},guest_heap_chunk,read_write,image);
        }
        // 故障定位專用：chunk 標頭在發布後不再變動；僅保護標頭，payload 權限維持可寫。
        // 混合權限的首個宿主頁沿精確回退處理，讓越界寫入在原客體 RIP 產生故障。
        // 此模式改變頁面布局與執行成本，預設關閉，不用於效能驗收或正式遊戲設定。
        static const bool guard_headers=[] {const auto* value=std::getenv("X64ARM_GUEST_HEAP_HEADER_GUARD");
            return value && std::string_view(value)=="1";}();
        if(guard_headers)memory.protect(GuestAddress{chunk},guest_heap_header,permission(Access::Read));
        // 狀態頁 +16 是已建立範圍的長度（客體常式以此判斷指標是否屬於配置區）。
        if(!guest_heap_chunked_ && !reused){guest_heap_next_+=guest_heap_chunk;memory.store(GuestAddress{guest_heap_state_.value+16},64,guest_heap_next_-guest_heap_base_);}
        if(first){
            first->created=true;
            first->tail=linked<count?chunk+guest_heap_header+linked*block:0;
        }
        return chunk+guest_heap_header;
    };
    if(heap!=process_heap){
        // 私有 heap 的串列頭在宿主（x86 chunk 模式與 x64 連續保留區）；協調者於一致邊界補充，worker 在狀態頁鎖內取用。
        const auto found=guest_private_heaps_.find(heap);
        if(found==guest_private_heaps_.end() || found->second.heads.size()<=cls)return 0;
        auto& head=found->second.heads[cls];
        auto result=head?head:fill(heap);
        // 首 8 bytes 是空閒串列指標；取出後清零，未用過的區塊全為零（與一般 heap 新區塊相同）。
        if(result){head=memory.load(GuestAddress{result},64);memory.store(GuestAddress{result},64,0);++guest_heap_mutations_;}
        return result;
    }
    const GuestAddress lock{guest_heap_state_.value},head{guest_heap_state_.value+guest_heap_heads+cls*8};
    // 有界自旋：鎖由其他客體執行緒短暫持有；取不到就改走一般 heap，不等待。
    bool locked=false;
    for(unsigned n=0;n<4096 && !locked;++n)locked=memory.atomic_rmw(lock,32,GuestMemory::AtomicRmw::CompareExchange,1,0)==0;
    if(!locked)return 0;
    std::uint64_t result=0;
    try{
        guest_heap_publish_deferred(memory);
        result=memory.load(head,64);
        if(!result)result=fill(0);
        if(result){memory.store(head,64,memory.load(GuestAddress{result},64));memory.store(GuestAddress{result},64,0);++guest_heap_mutations_;}
    }catch(...){memory.store(lock,32,0);throw;}
    memory.store(lock,32,0);
    return result;
}
std::uint64_t WindowsServices::guest_heap_block_size(GuestMemory& memory, std::uint64_t address) {
    return guest_heap_block_size_impl(memory,address);
}
std::uint64_t WindowsServices::guest_heap_owner(GuestMemory& memory, std::uint64_t address) {
    const auto owner=memory.load(GuestAddress{(address&~(guest_heap_chunk-1))+24},64);
    return owner?owner:process_heap;
}
bool WindowsServices::validate_guest_heap(GuestMemory& memory,std::uint64_t heap,std::uint64_t pointer) const {
    // HeapValidate／CRT heap 檢查沿用完整服務邊界；原生 worker 已停止，才能把全域串列與
    // 每執行緒快取視為同一個快照。不要把此檢查加入可與 worker 同時執行的本地配置服務。
    if(!guest_heap_chunked_ && !guest_heap_base_)return !pointer;
    if(!guest_heap_chunked_ && heap!=process_heap && !guest_private_heaps_.contains(heap))return !pointer;
    if(pointer && !guest_heap_contains(pointer))return false;
    try {
        const auto expected_owner=heap==process_heap?0:heap;
        const auto& storage=guest_heap_chunks(this);
        const auto* levels=storage.levels(expected_owner);
        const auto read_block=[&](std::uint64_t address,std::uint64_t expected_class=0){
            if(!guest_heap_contains(address))return UINT64_C(0);
            const auto chunk=address&~(guest_heap_chunk-1);
            if(memory.load(GuestAddress{chunk},64)!=guest_heap_magic ||
               memory.load(GuestAddress{chunk+24},64)!=expected_owner)return UINT64_C(0);
            const auto cls=memory.load(GuestAddress{chunk+8},64),size=memory.load(GuestAddress{chunk+16},64);
            return valid_block(address,cls,size) && (!expected_class || cls==expected_class) &&
                   !(levels && (*levels)[cls].excludes(address))?size:UINT64_C(0);
        };
        // 標頭可能與 payload 分屬不同映射。有效的權限切段可以跨過，缺頁則一律拒絕。
        const auto mapped_range=[&](std::uint64_t at,std::uint64_t limit){
            while(at<limit){
                const auto region=memory.query(GuestAddress{at});
                if(!region || !region->size || region->size>UINT64_MAX-region->base.value)return false;
                const auto end=region->base.value+region->size;
                if(end<=at)return false;
                at=end;
            }
            return true;
        };
        const auto pointer_size=pointer?read_block(pointer):0;
        if(pointer && (!pointer_size || !mapped_range(pointer,pointer+pointer_size)))return false;
        const auto pointer_class=pointer?guest_heap_class(pointer_size):0;
        std::uint64_t chunks=0;
        if(guest_heap_chunked_)for(const auto bits:guest_heap_chunk_bits_)chunks+=static_cast<std::uint64_t>(std::popcount(bits));
        else chunks=(guest_heap_next_-guest_heap_base_)/guest_heap_chunk;
        const auto maximum_nodes=chunks*((guest_heap_chunk-guest_heap_header)/16);
        if(!pointer){
            const auto valid_chunk=[&](std::uint64_t chunk){
                if(memory.load(GuestAddress{chunk},64)!=guest_heap_magic)return false;
                const auto owner=memory.load(GuestAddress{chunk+24},64);
                if(owner!=expected_owner)return owner==0 || runtime_.private_heaps.contains(owner);
                const auto cls=memory.load(GuestAddress{chunk+8},64),size=memory.load(GuestAddress{chunk+16},64);
                return valid_block(chunk+guest_heap_header,cls,size) && mapped_range(chunk,chunk+guest_heap_chunk);
            };
            if(guest_heap_chunked_){
                for(std::size_t word=0;word<guest_heap_chunk_bits_.size();++word)
                    for(auto bits=guest_heap_chunk_bits_[word];bits;bits&=bits-1U)
                        if(!valid_chunk((static_cast<std::uint64_t>(word)<<24)|
                            (static_cast<std::uint64_t>(std::countr_zero(bits))<<18)))return false;
            }else for(auto chunk=guest_heap_base_;chunk<guest_heap_next_;chunk+=guest_heap_chunk){
                // 只有已銷毀的私有 heap 可留下空洞。串列剛好耗盡時也須檢出整段映射意外消失。
                if(!memory.mapped(GuestAddress{chunk})){
                    if(std::find(storage.holes.begin(),storage.holes.end(),chunk)==storage.holes.end())return false;
                }else if(!valid_chunk(chunk))return false;
            }
        }
        std::unordered_set<std::uint64_t> free;
        const auto collect=[&](std::uint64_t at,std::uint64_t cls,std::uint64_t limit,std::optional<unsigned> expected_count={}){
            unsigned count=0;
            for(;at;at=memory.load(GuestAddress{at},64)){
                if(count>=limit || !read_block(at,cls) || !free.insert(at).second)return false;
                ++count;
            }
            return !expected_count || count==*expected_count;
        };
        const auto first=pointer?pointer_class:1,last=pointer?pointer_class:guest_heap_class(guest_heap_limit+guest_heap_aligned_header);
        if(heap==process_heap){
            if(!guest_heap_state_.value || memory.load(guest_heap_state_,32))return false;
            for(auto cls=first;cls<=last;++cls)
                if(!collect(memory.load(GuestAddress{guest_heap_state_.value+guest_heap_heads+cls*8},64),cls,maximum_nodes))return false;
            for(auto cls=first;cls<=last && cls<guest_heap_deferred_.size();++cls)
                if(!collect(guest_heap_deferred_[cls].first,cls,maximum_nodes))return false;
            if(!x86_)for(const auto& [id,thread]:threads_.items){(void)id;
                if(!thread.teb || !memory.mapped(GuestAddress{thread.teb+guest_heap_cache_offset}))continue;
                for(auto cls=first;cls<=std::min<std::uint64_t>(last,guest_heap_cache_classes);++cls){
                    const auto count=memory.load(GuestAddress{thread.teb+guest_heap_cache_count_offset+cls},8);
                    if(count>guest_heap_cache_limit || !collect(memory.load(GuestAddress{thread.teb+guest_heap_cache_offset+cls*8},64),
                        cls,guest_heap_cache_limit,static_cast<unsigned>(count)))return false;
                }
            }
        }else if(const auto found=guest_private_heaps_.find(heap);found!=guest_private_heaps_.end()){
            for(auto cls=first;cls<=last && cls<found->second.heads.size();++cls)
                if(!collect(found->second.heads[cls],cls,maximum_nodes))return false;
        }
        return !pointer || !free.contains(pointer);
    }catch(const MemoryFault&){return false;}
     catch(const HostCallFault&){return false;}
     catch(const std::invalid_argument&){return false;}
     catch(const std::bad_alloc&){return false;}
}
void WindowsServices::guest_heap_defer_free(GuestMemory& memory,std::uint64_t address,std::uint64_t cls) {
    auto& [first,last]=guest_heap_deferred_.at(static_cast<std::size_t>(cls));
    memory.store(GuestAddress{address},64,first);
    if(!first)last=address;
    first=address;guest_heap_deferred_pending_=true;++guest_heap_mutations_;
}
void WindowsServices::guest_heap_publish_deferred(GuestMemory& memory) {
    // 僅在已取得客體配置鎖的協調者呼叫；每級距以尾節點一次串接，無需逐塊搬移。
    if(!guest_heap_deferred_pending_)return;
    for(std::size_t cls=1;cls<guest_heap_deferred_.size();++cls){
        auto& [first,last]=guest_heap_deferred_[cls];if(!first)continue;
        const GuestAddress head{guest_heap_state_.value+guest_heap_heads+cls*8};
        memory.store(GuestAddress{last},64,memory.load(head,64));
        memory.store(head,64,first);first=last=0;
    }
    guest_heap_deferred_pending_=false;
}
void WindowsServices::guest_heap_free(GuestMemory& memory, std::uint64_t address) {
    const auto block=guest_heap_block_size(memory,address);
    if(const auto owner=guest_heap_owner(memory,address);owner!=process_heap){
        // 私有 heap 的串列頭在宿主：x86 的常駐配方只持狀態頁鎖就會讀寫它，協調者本地服務（其他 worker 仍在執行）不可直接改，交回完整路徑。
        if(local_plain_service_ && guest_heap_chunked_)throw LocalServiceRefused{};
        const auto found=guest_private_heaps_.find(owner);
        if(found==guest_private_heaps_.end() || found->second.heads.size()<=guest_heap_class(block))throw HostCallFault("配置區區塊的私有 heap 不存在");
        auto& head=found->second.heads[guest_heap_class(block)];
        memory.store(GuestAddress{address},64,head);head=address;++guest_heap_mutations_;
        return;
    }
    const GuestAddress lock{guest_heap_state_.value},head{guest_heap_state_.value+guest_heap_heads+guest_heap_class(block)*8};
    // 全體停駐的服務邊界可能截在另一客體的鎖內；自旋不能使該擁有者前進。
    // 已釋放區塊立即由宿主串列接管，成功取鎖後再發布，不能直接改動仍由客體持有的全域串列。
    if(memory.atomic_rmw(lock,32,GuestMemory::AtomicRmw::CompareExchange,1,0)!=0){
        guest_heap_defer_free(memory,address,guest_heap_class(block));return;
    }
    try{guest_heap_publish_deferred(memory);memory.store(GuestAddress{address},64,memory.load(head,64));memory.store(head,64,address);++guest_heap_mutations_;}
    catch(...){memory.store(lock,32,0);throw;}
    memory.store(lock,32,0);
}
bool WindowsServices::guest_heap_private_ready(std::uint64_t heap) {
    const auto found=guest_private_heaps_.find(heap);
    if(found==guest_private_heaps_.end())return false;
    auto& lists=found->second;
    if(!lists.heads.empty())return true;
    if(++lists.requests<1024)return false;
    lists.heads.assign(static_cast<std::size_t>(guest_heap_class(guest_heap_small_limit+guest_heap_aligned_header))+1,0);
    ++guest_heap_topology_generation_;
    return true;
}
void WindowsServices::guest_heap_destroy(GuestMemory& memory, std::uint64_t heap) {
    // HeapDestroy 歸還此 heap 的所有 chunk：解除映射、清除位元圖並移除保留區登錄。
    const auto found=guest_private_heaps_.find(heap);
    if(found==guest_private_heaps_.end())return;
    if(!found->second.heads.empty() && !guest_heap_chunked_){
        // x64 連續保留區：解除此 heap 的 chunk 映射並記為空洞，之後的 chunk 補充優先重用；範圍長度與保留區登錄不變。
        // 其他 chunk 的走訪與驗證略過未映射者；指向已銷毀 heap 的懸置指標與 Windows 相同屬未定義行為。
        auto& holes=guest_heap_chunks(this).holes;
        for(auto chunk=guest_heap_base_;chunk<guest_heap_next_;chunk+=guest_heap_chunk){
            if(!memory.mapped(GuestAddress{chunk}) || memory.load(GuestAddress{chunk},64)!=guest_heap_magic ||
               memory.load(GuestAddress{chunk+24},64)!=heap)continue;
            memory.unmap(GuestAddress{chunk},guest_heap_chunk);holes.push_back(chunk);
        }
        ++guest_heap_mutations_;
    }else if(!found->second.heads.empty()){
        for(std::size_t word=0;word<guest_heap_chunk_bits_.size();++word)
            for(auto bits=guest_heap_chunk_bits_[word];bits;bits&=bits-1U){
                const auto bit=static_cast<unsigned>(std::countr_zero(bits));
                const auto chunk=(static_cast<std::uint64_t>(word)<<24)|(static_cast<std::uint64_t>(bit)<<18);
                if(memory.load(GuestAddress{chunk+24},64)!=heap)continue;
                memory.unmap(GuestAddress{chunk},guest_heap_chunk);
                guest_heap_chunk_bits_[word]&=~(UINT64_C(1)<<bit);
                ++guest_heap_chunk_generation_;
                runtime_.virtual_regions.erase(chunk);
            }
        ++guest_heap_mutations_;
    }
    if(!found->second.heads.empty())guest_heap_chunks(this).first.erase(heap);
    guest_private_heaps_.erase(found);
    ++guest_heap_topology_generation_;
}
const std::vector<std::pair<std::uint64_t,std::uint64_t>>& WindowsServices::guest_heap_allocated_blocks(GuestMemory& memory, std::uint64_t heap) {
    // x86 沒有客體常式，配置與釋放都經宿主，變動計數準確；只在變動或改查其他 heap 後重建。
    // x64 客體常式直接改串列、不更新計數，每次重建並在客體鎖內讀取串列。
    // 已配置區塊逐一列出；同一 chunk 內相鄰的空閒區塊合併為一段，存入 guest_heap_walk_free_。
    if(guest_heap_chunked_ && guest_heap_walk_generation_==guest_heap_mutations_ && guest_heap_walk_heap_==heap)return guest_heap_walk_blocks_;
    guest_heap_walk_blocks_.clear();guest_heap_walk_free_.clear();
    if(!guest_heap_chunked_ && (!guest_heap_base_ || (heap!=process_heap && !guest_private_heaps_.contains(heap))))return guest_heap_walk_blocks_;
    const auto owner=heap==process_heap?0:heap;
    std::vector<std::uint64_t> chunks;std::uint64_t total=0;
    const auto add_chunk=[&](std::uint64_t chunk){
        if(!memory.mapped(GuestAddress{chunk}) || memory.load(GuestAddress{chunk},64)!=guest_heap_magic)return;
        const auto block=memory.load(GuestAddress{chunk+16},64);if(!block || memory.load(GuestAddress{chunk+24},64)!=owner)return;
        chunks.push_back(chunk);total+=(guest_heap_chunk-guest_heap_header)/block;
    };
    if(guest_heap_chunked_){
        for(std::size_t word=0;word<guest_heap_chunk_bits_.size();++word)
            for(auto bits=guest_heap_chunk_bits_[word];bits;bits&=bits-1U)
                add_chunk((static_cast<std::uint64_t>(word)<<24)|(static_cast<std::uint64_t>(std::countr_zero(bits))<<18));
    }else for(auto chunk=guest_heap_base_;chunk<guest_heap_next_;chunk+=guest_heap_chunk)add_chunk(chunk);
    // 空閒區塊沿各級距串列收集；長度以區塊總數為上限，損毀的串列不會造成無窮迴圈。
    std::unordered_set<std::uint64_t> free;
    const auto collect=[&](std::uint64_t at){for(std::uint64_t n=0;at && n<=total;++n){free.insert(at);at=memory.load(GuestAddress{at},64);}};
    if(heap==process_heap){
        const GuestAddress lock{guest_heap_state_.value};bool locked=false;
        for(std::uint64_t n=0;n<(UINT64_C(1)<<24) && !locked;++n)locked=memory.atomic_rmw(lock,32,GuestMemory::AtomicRmw::CompareExchange,1,0)==0;
        if(!locked)throw HostCallFault("配置區鎖長時間被持有");
        try{for(std::uint64_t cls=1;cls<=guest_heap_class(guest_heap_limit+guest_heap_aligned_header);++cls)
            collect(memory.load(GuestAddress{guest_heap_state_.value+guest_heap_heads+cls*8},64));}
        catch(...){memory.store(lock,32,0);throw;}
        memory.store(lock,32,0);
        for(const auto& [first,last]:guest_heap_deferred_){(void)last;collect(first);}
        // x64 各執行緒級距快取中的區塊同屬空閒。其他執行緒可能正在改自己的快取（只影響走訪結果），
        // 只跟隨配置區內已映射的指標，且每級距不超過上限，讀到不一致的串列不會越界或無窮迴圈。
        if(!x86_)for(const auto& [id,thread]:threads_.items){(void)id;
            if(!thread.teb || !memory.mapped(GuestAddress{thread.teb+guest_heap_cache_offset}))continue;
            for(std::uint64_t cls=1;cls<=guest_heap_cache_classes;++cls){
                auto at=memory.load(GuestAddress{thread.teb+guest_heap_cache_offset+cls*8},64);
                for(unsigned n=0;at && n<=guest_heap_cache_limit && guest_heap_contains(at) && memory.mapped(GuestAddress{at});++n){
                    free.insert(at);at=memory.load(GuestAddress{at},64);}
            }
        }
    }else if(const auto found=guest_private_heaps_.find(heap);found!=guest_private_heaps_.end())
        for(const auto at:found->second.heads)collect(at);
    const auto* levels=guest_heap_chunks(this).levels(owner);
    for(const auto chunk:chunks){
        const auto block=memory.load(GuestAddress{chunk+16},64);
        const auto cls=memory.load(GuestAddress{chunk+8},64);
        if(!valid_block(chunk+guest_heap_header,cls,block))throw HostCallFault("走訪配置區時的級距標頭不符");
        const auto tail=levels?(*levels)[cls].tail:0;
        const auto pending=tail && (tail&~(guest_heap_chunk-1))==chunk?tail:chunk+guest_heap_chunk;
        for(auto at=chunk+guest_heap_header;at+block<=chunk+guest_heap_chunk;at+=block){
            if(at<pending && !free.contains(at)){guest_heap_walk_blocks_.emplace_back(at,block);continue;}
            if(!guest_heap_walk_free_.empty() && guest_heap_walk_free_.back().first+guest_heap_walk_free_.back().second==at)
                guest_heap_walk_free_.back().second+=block;
            else guest_heap_walk_free_.emplace_back(at,block);
        }
    }
    std::sort(guest_heap_walk_blocks_.begin(),guest_heap_walk_blocks_.end());
    std::sort(guest_heap_walk_free_.begin(),guest_heap_walk_free_.end());
    guest_heap_walk_generation_=guest_heap_chunked_?guest_heap_mutations_:UINT64_MAX;guest_heap_walk_heap_=heap;
    return guest_heap_walk_blocks_;
}
void WindowsServices::guest_heap_flush_thread_cache(GuestMemory& memory, std::uint64_t teb) {
    // 執行緒結束、TEB 回收前：把級距快取的區塊依序推回全域串列（配置區鎖內），避免 TEB 回收後永久遺失。
    // 客體鎖忙時改交宿主待發布串列，TEB 回收後仍保有這些空閒區塊。
    if(x86_ || !guest_heap_base_ || !guest_heap_state_.value || !teb || !memory.mapped(GuestAddress{teb+guest_heap_cache_offset}))return;
    const GuestAddress lock{guest_heap_state_.value};
    const bool locked=memory.atomic_rmw(lock,32,GuestMemory::AtomicRmw::CompareExchange,1,0)==0;
    try{
        if(locked)guest_heap_publish_deferred(memory);
        for(std::uint64_t cls=1;cls<=guest_heap_cache_classes;++cls){
            const GuestAddress cache{teb+guest_heap_cache_offset+cls*8},head{guest_heap_state_.value+guest_heap_heads+cls*8};
            auto at=memory.load(cache,64);
            for(unsigned n=0;at && n<=guest_heap_cache_limit && guest_heap_contains(at);++n){
                const auto next=memory.load(GuestAddress{at},64);
                if(locked){memory.store(GuestAddress{at},64,memory.load(head,64));memory.store(head,64,at);}
                else guest_heap_defer_free(memory,at,cls);
                at=next;}
            memory.store(cache,64,0);memory.store(GuestAddress{teb+guest_heap_cache_count_offset+cls},8,0);
        }
    }catch(...){if(locked)memory.store(lock,32,0);throw;}
    if(locked)memory.store(lock,32,0);
    ++guest_heap_mutations_;
}
bool WindowsServices::free_heap(GuestMemory& memory, std::uint64_t address, const GuestState& state) {
    if(graphics_local())throw HostCallFault("worker 上的 D3D11 服務不可釋放 heap");
    if (!address) return true;
    if (guest_heap_contains(address)) {guest_heap_free(memory,address);return true;}
    const auto found = allocations_.find(address);
    if (found == allocations_.end()) return false;
    const auto active = [&](const GuestState& context) { const auto sp = context.reg(Gpr::Rsp); return sp <= UINT64_MAX - 40 && address < sp + 40 && sp < address + found->second; };
    if (active(state) || std::any_of(runtime_.callbacks.begin(), runtime_.callbacks.end(), [&](const CallbackFrame& frame) { return active(frame.saved); }))
        throw HostCallFault("free 不可釋放正在使用的呼叫框架");
    if(retain_heap_quick(memory,found))return true;
    // 一般釋放會解除映射：狀態寫鎖期間交回完整路徑（retain_heap_quick 回傳 false 前未改動表格）。
    if(detail::heap_state_writer_active())throw HostCallFault("heap 狀態寫鎖路徑需要解除映射");
    return release_heap_block(memory,found);
}
bool WindowsServices::retain_heap_quick(GuestMemory& memory,std::map<std::uint64_t,std::size_t>::iterator allocation){
    // 只保留 process heap 與可成長私有 heap 的小物件；有上限的私有 heap 仍立即歸還，維持其容量契約。
    // 驗證完成前預設停用；X64ARM_HEAP_QUICK=1 才啟用。停用時行為與一般釋放完全相同。
    static const bool enabled=[]{const auto* value=std::getenv("X64ARM_HEAP_QUICK");return value && std::string_view(value)=="1";}();
    // 大區塊清單（見 heap_large_quick_min）：《Forza Horizon 6》開機到標題約 1.9 萬組 >64 KiB 的 process heap 與 0.9 萬組 >4 KiB 的
    // 私有 heap 配置／釋放，每次都映射或解除映射而全停（合計約 5 萬次、5 秒）。X64ARM_HEAP_LARGE_QUICK=0 關閉。
    static const bool large_enabled=[]{const auto* value=std::getenv("X64ARM_HEAP_LARGE_QUICK");return !value || std::string_view(value)!="0";}();
    const auto address=allocation->first;const auto size=heap_extent(address,allocation->second);
    const bool large=size>heap_quick_classes*16;
    // 依級距取整的 x64 清單種類少、每種都常用：深度與額度放寬，由額度控管保留量。
    const auto large_depth=x86_?heap_large_quick_depth:heap_large_class_depth,large_budget=x86_?heap_large_quick_budget:heap_large_class_budget;
    auto& large_stats=detail::heap_large_stats();if(size>=heap_large_quick_min)++large_stats.freed;
    if(!size || (size&15U) || (large?!large_enabled || size<heap_large_quick_min || size>(x86_?heap_large_quick_max_x86:heap_large_quick_max_x64):!enabled))return false;
    const auto owner=runtime_.heap_owners.find(address);const auto heap=owner==runtime_.heap_owners.end()?process_heap:owner->second;
    if(heap!=process_heap){const auto limits=runtime_.private_heaps.find(heap);if(limits==runtime_.private_heaps.end() || limits->second.first)return false;}
    if(large){
        // 重用必須能完整清零。應用程式若在配置期間改過部分頁面的保護，
        // 直接歸還不可寫的區塊，避免保留到下一次配置才在填零途中失敗。
        try{memory.check(GuestAddress{address},size,Access::Write);}
        catch(const MemoryFault&){return false;}
        auto& bins=heap_quick_bins_[heap];
        if(const auto same=bins.large.find(size);same!=bins.large.end() && same->second.size()>=large_depth)return false;
        // 額度不足時先淘汰最舊的保留區塊；淘汰走一般釋放（只動其他位址的節點，本區塊的迭代器不受影響）。
        // 淘汰會解除映射：狀態寫鎖期間交回完整路徑（此前只建立了空的清單項目）。
        if(bins.large_bytes+size>large_budget && detail::heap_state_writer_active())throw HostCallFault("heap 狀態寫鎖路徑需要淘汰保留區塊");
        while(bins.large_bytes+size>large_budget && !bins.large_age.empty()){++large_stats.evicted;evict_heap_quick_block(memory,bins.large_age.begin()->second);}
        if(bins.large_bytes+size>large_budget)return false;
        const auto age=++bins.large_clock;
        const auto [quick,inserted]=heap_quick_blocks_.emplace(address,HeapQuickBlock{size,heap,age});(void)quick;
        if(!inserted)throw HostCallFault("heap 快速重用區塊重複");
        bins.large[size].push_back(address);bins.large_age.emplace(age,address);bins.large_bytes+=size;
        unsigned page_count=0;const auto pages=heap_block_pages(address,size,page_count);
        for(unsigned i=0;i<page_count;++i)++heap_quick_pages_[pages[i]];
        if(heap!=process_heap){runtime_.private_heaps.at(heap).second-=size;runtime_.heap_owners.erase(address);}
        heap_slack_.erase(address);++large_stats.retained;
        allocations_.erase(allocation);runtime_.heap_generations.erase(address);gui_.task_allocations.erase(address);
        return true;
    }
    auto& bins=heap_quick_bins_[heap];
    auto& activity=bins.activity[size/16-1];
    if(activity<heap_quick_activation){++activity;return false;}
    auto& list=bins.lists[size/16-1];
    if(list.size()>=heap_quick_depth)return false;
    // 觸及的每一頁都須仍有其他存活物件；否則走一般釋放，讓空頁立即解除映射。
    unsigned page_count=0;const auto pages=heap_block_pages(address,size,page_count);
    for(unsigned i=0;i<page_count;++i){
        const auto references=runtime_.heap_pages.find(pages[i]);if(references==runtime_.heap_pages.end())return false;
        const auto quick_pages=heap_quick_pages_.find(pages[i]);const auto retained=quick_pages==heap_quick_pages_.end()?0U:quick_pages->second;
        if(references->second<=retained+1U)return false;
    }
    if(list.capacity()<heap_quick_depth)list.reserve(heap_quick_depth);
    const auto [quick,inserted]=heap_quick_blocks_.emplace(address,HeapQuickBlock{size,heap});(void)quick;
    if(!inserted)throw HostCallFault("heap 快速重用區塊重複");
    list.push_back(address);
    for(unsigned i=0;i<page_count;++i)++heap_quick_pages_[pages[i]];
    // 比照一般釋放：私有 heap 扣除用量並移除擁有者，區塊在清單中視為已釋放。
    if(heap!=process_heap){runtime_.private_heaps.at(heap).second-=size;runtime_.heap_owners.erase(owner);}
    allocations_.erase(allocation);runtime_.heap_generations.erase(address);gui_.task_allocations.erase(address);
    return true;
}
void WindowsServices::evict_heap_quick_block(GuestMemory& memory,std::uint64_t address){
    // 自快速清單移出並走一般釋放；同頁其他快速區塊可能在一般釋放中連帶歸還。
    const auto quick=heap_quick_blocks_.find(address);if(quick==heap_quick_blocks_.end())return;
    const auto size=quick->second.size;const auto heap=quick->second.heap;
    const auto bins=heap_quick_bins_.find(heap);if(bins==heap_quick_bins_.end())throw HostCallFault("heap 快速重用清單不一致");
    if(size>heap_quick_classes*16){
        const auto list=bins->second.large.find(size);if(list==bins->second.large.end())throw HostCallFault("heap 大區塊清單不一致");
        const auto item=std::find(list->second.begin(),list->second.end(),address);if(item==list->second.end())throw HostCallFault("heap 大區塊清單不一致");
        list->second.erase(item);bins->second.large_bytes-=size;if(list->second.empty())bins->second.large.erase(list);
        bins->second.large_age.erase(quick->second.age);
    }else{
        auto& list=bins->second.lists[size/16-1];
        const auto item=std::find(list.begin(),list.end(),address);if(item==list.end())throw HostCallFault("heap 快速重用清單不一致");
        list.erase(item);
    }
    heap_quick_blocks_.erase(quick);
    unsigned page_count=0;const auto pages=heap_block_pages(address,size,page_count);
    for(unsigned i=0;i<page_count;++i){const auto entry=heap_quick_pages_.find(pages[i]);if(entry==heap_quick_pages_.end() || !entry->second)throw HostCallFault("heap 快速重用頁計數不一致");if(!--entry->second)heap_quick_pages_.erase(entry);}
    const auto [entry,inserted]=allocations_.emplace(address,size);
    if(!inserted)throw HostCallFault("heap 快速重用區塊與存活物件重疊");
    // 一般釋放會扣除私有 heap 的用量並移除擁有者；先恢復保留時扣掉的帳目。
    if(heap!=process_heap){runtime_.heap_owners.emplace(address,heap);runtime_.private_heaps.at(heap).second+=size;}
    (void)release_heap_block(memory,entry);
}
void WindowsServices::evict_heap_quick_page(GuestMemory& memory,std::uint64_t page){
    // 頁面上已沒有存活物件：歸還其中所有快速區塊，頁面隨最後一個參照解除映射。
    std::vector<std::uint64_t> blocks;const auto reach=heap_quick_classes*16;
    // 大區塊清單不隨頁面淨空歸還（由保留量上限控管），這裡只處理小物件。
    for(auto at=heap_quick_blocks_.lower_bound(page>=reach?page-reach:0);at!=heap_quick_blocks_.end() && at->first<page+GuestMemory::guest_page_size;++at)
        if(at->second.size<=reach && at->first+at->second.size>page)blocks.push_back(at->first);
    for(const auto address:blocks)evict_heap_quick_block(memory,address);
}
void WindowsServices::flush_heap_quick(GuestMemory& memory){
    // 依位址順序走一般釋放流程，頁面參照與相鄰空洞合併的結果與逐一釋放相同。
    while(!heap_quick_blocks_.empty())evict_heap_quick_block(memory,heap_quick_blocks_.begin()->first);
}
void WindowsServices::flush_heap_quick(GuestMemory& memory,std::uint64_t heap){
    // 只歸還指定 heap 的區塊；其他 heap 的清單不受影響。
    std::vector<std::uint64_t> blocks;
    for(const auto& [address,block]:heap_quick_blocks_)if(block.heap==heap)blocks.push_back(address);
    for(const auto address:blocks)evict_heap_quick_block(memory,address);
}
bool WindowsServices::release_heap_block(GuestMemory& memory,std::map<std::uint64_t,std::size_t>::iterator found){
    const auto address=found->first;
    // 取整的差額在此加回：以下映射、位址與用量都以實際占用的範圍歸還。
    if(const auto slack=heap_slack_.find(address);slack!=heap_slack_.end()){found->second+=slack->second;heap_slack_.erase(slack);}
    constexpr std::uint64_t page=GuestMemory::guest_page_size,mask=page-1;
    const auto end=address+found->second,full_begin=(address+mask)&~mask,full_end=end&~mask;
    std::array<std::uint64_t,2> edges{};unsigned count=0;
    if((address&mask) || found->second<page)edges[count++]=address&~mask;
    if((end&mask) && (!count || edges[0]!=(end&~mask)))edges[count++]=end&~mask;
    // 先取得回收節點，避免宿主配置失敗後遺失已釋放的位址區間。
    auto [released,inserted]=free_heap_blocks_.emplace(address,found->second);
    if(!inserted)throw HostCallFault("heap 釋放區間重複");
    try{free_heap_sizes_.emplace(found->second,address);}catch(...){free_heap_blocks_.erase(released);throw;}
    if(full_end>full_begin)memory.unmap(GuestAddress{full_begin},static_cast<std::size_t>(full_end-full_begin));
    std::array<std::uint64_t,2> quick_only{};unsigned quick_only_count=0;
    for(unsigned i=0;i<count;++i){auto page_entry=runtime_.heap_pages.find(edges[i]);if(page_entry==runtime_.heap_pages.end() || !page_entry->second)throw HostCallFault("heap backing 頁計數不一致");if(!--page_entry->second){memory.unmap(GuestAddress{edges[i]},page);runtime_.heap_pages.erase(page_entry);}
        else if(const auto quick=heap_quick_pages_.find(edges[i]);quick!=heap_quick_pages_.end() && quick->second==page_entry->second)quick_only[quick_only_count++]=edges[i];}
    if(const auto owner=runtime_.heap_owners.find(address);owner!=runtime_.heap_owners.end()){runtime_.private_heaps.at(owner->second).second-=found->second;runtime_.heap_owners.erase(owner);}
    allocations_.erase(address);
    runtime_.heap_generations.erase(address);
    gui_.task_allocations.erase(address);
    // 配置器在物件間保留 16 bytes；連同這些間隙合併，較大的重配才可使用相鄰空洞。
    if(released!=free_heap_blocks_.begin()){
        const auto previous=std::prev(released);
        if(previous->first+previous->second+16>=released->first){
            auto size_node=free_heap_sizes_.extract({previous->second,previous->first});
            free_heap_sizes_.erase({released->second,released->first});
            previous->second=static_cast<std::size_t>(std::max(previous->first+previous->second,end)-previous->first);
            free_heap_blocks_.erase(released);released=previous;
            size_node.value()={released->second,released->first};free_heap_sizes_.insert(std::move(size_node));
        }
    }
    for(auto next=std::next(released);next!=free_heap_blocks_.end() && released->first+released->second+16>=next->first;next=std::next(released)){
        auto size_node=free_heap_sizes_.extract({released->second,released->first});
        free_heap_sizes_.erase({next->second,next->first});
        released->second=static_cast<std::size_t>(std::max(released->first+released->second,next->first+next->second)-released->first);
        free_heap_blocks_.erase(next);
        size_node.value()={released->second,released->first};free_heap_sizes_.insert(std::move(size_node));
    }
    // 合併完成後，再歸還只剩快速區塊的頁面；遞迴釋放不會碰到上方仍在使用的迭代器。
    for(unsigned i=0;i<quick_only_count;++i)evict_heap_quick_page(memory,quick_only[i]);
    return true;
}
namespace {
void trace_gui_callback_boundary(const char* stage,const GuestCallback& call,std::uint32_t process,std::uint64_t thread,
                                 std::size_t depth,std::size_t index,std::uint64_t result=0) {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_TRACE_GUI_INPUT");return value && std::string_view(value)=="all";}();
    if(!enabled || !call.user_mode_callback || call.arguments.size()!=4)return;
    const auto message=call.arguments[1];
    if(!((message>=0x100 && message<=0x107) || (message>=0x200 && message<=0x20e) || (message>=0xa0 && message<=0xad)))return;
    // 這是已分類 user-mode callback 的進入／返回邊界；含排程、巢狀工作與追蹤成本，並非 CPU 時間。
    const auto unix_ns=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const auto monotonic_ns=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    std::fprintf(stderr,"[gui-callback] stage=%s unix_ns=%lld monotonic_ns=%lld host_pid=%d guest_pid=%u thread=%llu depth=%zu index=%zu target=%llx hwnd=%llx message=%llx key=%llx flags=%llx result=%llx\n",
        stage,static_cast<long long>(unix_ns),static_cast<long long>(monotonic_ns),static_cast<int>(::getpid()),process,static_cast<unsigned long long>(thread),depth,index,
        static_cast<unsigned long long>(call.target),static_cast<unsigned long long>(call.arguments[0]),static_cast<unsigned long long>(message),
        static_cast<unsigned long long>(call.arguments[2]),static_cast<unsigned long long>(call.arguments[3]),static_cast<unsigned long long>(result));
}
}
void WindowsServices::enter_callback(GuestState& state, GuestMemory& memory) {
    auto& frame = runtime_.callbacks.back(); auto& call = frame.callbacks.at(frame.index);
    if(frame.continuation==Continuation::CrtExit){
        static const bool trace=std::getenv("X64ARM_TRACE_CRT_EXIT")!=nullptr;
        if(trace)std::fprintf(stderr,"[crt_exit] pid=%u thread=%llu enter=%#llx pending=%zu tls=%d quick=%d\n",
            process_id(),static_cast<unsigned long long>(threads_.current),static_cast<unsigned long long>(call.target),
            detail::exit_chain_table(runtime_,frame.value).size(),!call.arguments.empty(),bool(frame.value&(UINT64_C(1)<<33)));
    }
    // 卸載期間可能再進入 FLS 或 CRT 回呼。只記錄模組與相對位址，不讀取客體私有參數。
    if (runtime_.loader_shutdown && std::getenv("X64ARM_TRACE_THREAD_LIFE")) {
        try {
            const auto* image = module_image(call.target, true);
            const auto path = image ? std::u16string_view(image->path) : std::u16string_view(u"?");
            const auto name = utf16_to_utf8(path.substr(path.find_last_of(u"\\/") + 1));
            std::fprintf(stderr, "shutdown_callback pid=%u thread=%llu depth=%zu index=%zu count=%zu kind=%s module=%s offset=0x%llx\n",
                         process_id(), static_cast<unsigned long long>(threads_.current), runtime_.callbacks.size(),
                         frame.index, frame.callbacks.size(), call.dll_initializer ? "DllMain" : call.tls_initializer ? "TLS" : "callback",
                         name.c_str(), static_cast<unsigned long long>(image ? call.target - image->base : 0));
        } catch (...) { /* 診斷失敗不能阻斷客體卸載。 */ }
    }
    if (call.arguments.size() > 16 || (call.wide_arguments >> call.arguments.size()) || (call.floating_arguments >> call.arguments.size()) ||
        (call.floating_result && call.floating_result!=32 && call.floating_result!=64) || call.x86_register_arguments>2 ||
        call.x86_register_arguments>call.arguments.size() || (call.wide_arguments&((1U<<call.x86_register_arguments)-1U))) throw HostCallFault("callback 參數數量、寬度或暫存器無效");
    if(!handles(GuestAddress{call.target}))memory.check(GuestAddress{call.target}, 1, Access::Execute);
    for(const auto& write:call.writebacks){
        memory.check(GuestAddress{write.address},4,Access::Write);
        if(write.clear_mask!=UINT32_MAX)memory.check(GuestAddress{write.address},4,Access::Read);
    }
    for(const auto& write:call.writebacks){
        const auto previous=write.clear_mask==UINT32_MAX?0U:static_cast<std::uint32_t>(memory.load(GuestAddress{write.address},32));
        memory.store(GuestAddress{write.address},32,(previous&~write.clear_mask)|write.value);
    }
    retain_shell_callback(frame,call);
    if(call.gui_erase_window){
        const auto found=gui_.windows.find(call.gui_erase_window);
        if(found!=gui_.windows.end()){
            auto& dc=gui_.contexts[0x10000000+call.gui_erase_window];
            frame.gui_erase_clip=dc.paint_clip;frame.gui_erase_window=call.gui_erase_window;
            dc.paint_clip=gui_update_region(found->second);gui_refresh_dc_clip(dc);found->second.paint_erase=false;found->second.erasing=true;
        }
    }
    const auto original_sp=callback_stack::original(frame);
    if (original_sp < 256) {
        std::ostringstream diagnostic;diagnostic<<"callback 堆疊不足：thread="<<threads_.current<<" depth="<<runtime_.callbacks.size()<<" continuation="<<static_cast<unsigned>(frame.continuation)<<" saved_rip=0x"<<std::hex<<frame.saved.rip.value<<" saved_rsp=0x"<<original_sp<<" target=0x"<<call.target;
        throw HostCallFault(diagnostic.str());
    }
    if(!call.argument_bytes.empty()){
        // callback_stack 預留 256 位元組；所有 ABI 的 16 個參數均位於前 168 位元組。
        if(call.argument_bytes_index>=call.arguments.size() || call.argument_bytes.size()>64)
            throw HostCallFault("callback 引數資料超出堆疊保留範圍");
        const auto address=callback_stack::entry(frame,x86_)+176;
        memory.write(GuestAddress{address},call.argument_bytes);
        call.arguments[call.argument_bytes_index]=address;
    }
    if (x86_) {
        const auto sp=callback_stack::entry(frame,true);
        memory.check(GuestAddress{sp},(call.arguments.size()-call.x86_register_arguments+static_cast<unsigned>(std::popcount(call.wide_arguments))+1)*4,Access::Write);
        memory.store(GuestAddress{sp},32,callback_return_sites::site(true,callback_return_sites::Kind::Callback,callback_return_.value));
        std::uint64_t at=sp+4;
        for(std::size_t i=call.x86_register_arguments;i<call.arguments.size();++i){const bool wide=(call.wide_arguments&(1U<<i))!=0;memory.store(GuestAddress{at},wide?64:32,call.arguments[i]);at+=wide?8:4;}
        state=frame.saved;
        if(call.x86_register_arguments)state.reg(Gpr::Rcx)=static_cast<std::uint32_t>(call.arguments[0]);
        if(call.x86_register_arguments>1)state.reg(Gpr::Rdx)=static_cast<std::uint32_t>(call.arguments[1]);
        state.rip=GuestAddress{call.target};state.reg(Gpr::Rsp)=sp;
        trace_gui_callback_boundary("enter",call,process_id(),threads_.current,runtime_.callbacks.size(),frame.index);return;
    }
    const auto sp=callback_stack::entry(frame,false);
    memory.check(GuestAddress{sp}, 168, Access::Write);
    memory.store(GuestAddress{sp}, 64, callback_return_sites::site(false,callback_return_sites::Kind::Callback,callback_return_.value));
    // 先完成可能失敗的客體寫入，再提交暫存器；保留 fault 時原狀態，
    // 同時避免每次 x64 callback 將完整 GuestState 複製兩遍。
    for (std::size_t i = 4; i < call.arguments.size(); ++i)
        memory.store(GuestAddress{sp + 40 + (i - 4) * 8}, 64, call.arguments[i]);
    state = frame.saved; state.rip = GuestAddress{call.target}; state.reg(Gpr::Rsp) = sp;
    constexpr std::array registers{Gpr::Rcx, Gpr::Rdx, Gpr::R8, Gpr::R9};
    for (std::size_t i = 0; i < call.arguments.size(); ++i) {
        if (i < 4) {
            state.reg(registers[i])=call.arguments[i];
            if(call.floating_arguments&(1U<<i)){state.xmm[i].fill(0);for(unsigned byte=0;byte<8;++byte)state.xmm[i][byte]=static_cast<std::uint8_t>(call.arguments[i]>>(8*byte));}
        }
    }
    trace_gui_callback_boundary("enter",call,process_id(),threads_.current,runtime_.callbacks.size(),frame.index);
}
void WindowsServices::classify_callback(GuestCallback& callback, Continuation continuation) const {
    // 每次進入都依目前 GUI 註冊分類；比較器本身亦可註冊新的 callback。
    const auto target=callback.target;
    callback.user_mode_callback|=continuation==Continuation::WindowEnumeration || continuation==Continuation::GuiHook ||
        std::any_of(gui_.windows.begin(),gui_.windows.end(),[&](const auto& item){return item.second.procedure==target;}) ||
        std::any_of(gui_.classes.begin(),gui_.classes.end(),[&](const auto& item){return item.second.procedure==target;}) ||
        std::any_of(gui_.hooks.begin(),gui_.hooks.end(),[&](const auto& item){return item.second.procedure==target;}) ||
        std::any_of(gui_.timers.begin(),gui_.timers.end(),[&](const auto& item){return item.second.procedure==target;});
}
bool WindowsServices::local_callback_ready(const GuestState& state,const GuestMemory& memory,std::uint64_t target) const noexcept {
    if(!local_callback_frames_ || !target || runtime_.callbacks.size()>=127)return false;
    // enter_callback 在原堆疊下方保留 256 位元組並寫入返回位址與引數；目標不可執行或堆疊將觸及保護頁時交回完整路徑引發例外。
    const auto stack=x86_?state.reg(Gpr::Rsp)&UINT64_C(0xffffffff):state.reg(Gpr::Rsp);
    if(stack<4096)return false;
    try{
        if(!handles(GuestAddress{target}))memory.check(GuestAddress{target},1,Access::Execute);
        memory.check(GuestAddress{stack-512},512,Access::Write);
    }catch(...){return false;}
    return true;
}
void WindowsServices::start_callbacks(GuestState& state, GuestMemory& memory, std::vector<GuestCallback> callbacks, Continuation continuation, std::uint64_t value) {
    // 協調者本地服務不切換回呼框架，交回完整路徑。
    if (local_plain_service_ && !local_callback_start_) throw LocalServiceRefused{std::source_location::current(),static_cast<unsigned>(continuation)};
    if (runtime_.callbacks.size() >= 128) throw HostCallFault("客體 callback 巢狀深度超過上限");
    if(!gui_.hooks.empty())wrap_sent_messages(callbacks,continuation);
    for(auto& callback:callbacks)classify_callback(callback,continuation);
    runtime_.callbacks.emplace_back(state, std::move(callbacks), 0, continuation, value, exceptions_.stack.size());
    try {
        if(x86_ && continuation==Continuation::EtwProcess)runtime_.callbacks.back().etw_seh_boundary=static_cast<std::uint32_t>(memory.load(GuestAddress{state.fs_base},32));
        if(x86_)runtime_.callbacks.back().user_seh_boundary=static_cast<std::uint32_t>(memory.load(GuestAddress{state.fs_base},32));
        // 先保留整批訊息資料；第一個 callback 的巢狀 PeekMessage 不得釋放後續資料。
        for(const auto& call:runtime_.callbacks.back().callbacks)retain_shell_callback(runtime_.callbacks.back(),call);
        if (runtime_.callbacks.back().callbacks.empty()) {
            state.rip = callback_return_; state.reg(Gpr::Rax) = 0;
        } else enter_callback(state, memory);
    } catch (...) { finish_shell_callbacks(memory,runtime_.callbacks.back());runtime_.callbacks.pop_back(); throw; }
}
std::uint64_t WindowsServices::call_guest_nested(GuestState& state,GuestMemory& memory,
        std::uint64_t target,std::vector<std::uint64_t> arguments) {
    if(!has_nested_runner())throw HostCallFault("目前執行範圍無法完成巢狀客體回呼");
    const auto saved=state;const auto depth=runtime_.callbacks.size();const auto owner=threads_.current;
    // 沿用目前後端及真正的 ABI 框架；排程、例外與停止訊號仍交由核心處理。
    try {start_callbacks(state,memory,{{target,std::move(arguments)}},Continuation::NestedResult);}
    catch(...){state=saved;throw;}
    const auto stopped=[&]{return threads_.current==owner && runtime_.callbacks.size()==depth && state.rip==saved.rip;};
    const auto result=run_nested(state,memory,stopped);
    if(!stopped())throw NestedExecutionStop(result);
    const auto value=state.reg(Gpr::Rax);const auto tsc=state.tsc;
    state=saved;state.tsc=tsc;return value;
}
void WindowsServices::release_loader_notification() {
    if (runtime_.loader_owner != threads_.current || !runtime_.loader_depth)
        throw HostCallFault("DLL 執行緒通知的 loader lock ownership 不符");
    if (!--runtime_.loader_depth) runtime_.loader_owner = 0;
}
void WindowsServices::start_loader_callbacks(GuestState& state, GuestMemory& memory,
                                           std::vector<GuestCallback> callbacks,
                                           Continuation continuation, std::uint64_t value) {
    if (runtime_.loader_owner && runtime_.loader_owner != threads_.current)
        throw HostCallFault("DLL 執行緒通知必須先等待 loader lock");
    if (runtime_.loader_depth == UINT32_MAX) throw HostCallFault("loader lock 遞迴深度溢位");
    runtime_.loader_owner = threads_.current; ++runtime_.loader_depth;
    publish_loader_lock(memory,peb_base_.value,x86_,thread_identifier(runtime_.loader_owner),runtime_.loader_depth);
    try {
        start_callbacks(state, memory, std::move(callbacks), continuation, value);
        // ownership 隨 callback frame 保存，Sleep／排程切換不能釋放此鎖。
        runtime_.callbacks.back().loader_notification_lock = true;
    } catch (...) { release_loader_notification();publish_loader_lock(memory,peb_base_.value,x86_,thread_identifier(runtime_.loader_owner),runtime_.loader_depth);throw; }
}
void WindowsServices::discard_callbacks(std::size_t depth, GuestState& state, GuestMemory& memory) {
    if(depth>runtime_.callbacks.size())throw HostCallFault("callback 清理深度不合法");
    while(runtime_.callbacks.size()>depth) {
        const auto& traced=runtime_.callbacks.back();
        if(traced.index<traced.callbacks.size())trace_gui_callback_boundary("discard",traced.callbacks[traced.index],process_id(),threads_.current,runtime_.callbacks.size(),traced.index);
        if(runtime_.callbacks.back().continuation==Continuation::FiberDelete){const auto handle=runtime_.callbacks.back().value;runtime_.callbacks.pop_back();destroy_fiber(state,memory,handle);continue;}
        if(runtime_.callbacks.back().continuation==Continuation::Sort) {
            if(runtime_.sorts.empty())throw HostCallFault("qsort callback 清理時缺少排序狀態");
            runtime_.sorts.pop_back();
        }
        const auto& frame=runtime_.callbacks.back();
        if(frame.gui_erase_window)finish_gui_erase_callback(frame,0);
        if(frame.continuation==Continuation::NestedResult && frame.value)service_callback::cancel(this,frame.value);
        if(frame.continuation==Continuation::NativeV8Operation)discard_native_v8(memory,static_cast<std::uint32_t>(frame.value));
        if(frame.continuation==Continuation::NativeOperation){
            // NT 等待被捨棄（x64 的使用者 APC 經 NtContinue 捨棄框架）：Win32 等待登記時已複製 handle，釋放擷取的 handle 陣列與作業紀錄。
            // 其他 NT 作業的 scratch 可能仍被待命 I/O 引用，保留給原本的完成路徑。
            if(const auto op=native_operations_.find(frame.value);op!=native_operations_.end() &&
               (op->second.symbol=="NtWaitForSingleObject" || op->second.symbol=="NtSignalAndWaitForSingleObject" || op->second.symbol.starts_with("NtWaitForMultipleObjects"))){
                if(op->second.scratch)(void)free_heap(memory,op->second.scratch,state);
                native_operations_.erase(op);
            }
        }
        finish_shell_callbacks(memory,frame);
        if(frame.continuation==Continuation::CertificateFind)discard_certificate_find(state,memory,frame.value);
        if(frame.continuation==Continuation::DirectInputEnumeration)finish_dinput_enumeration(frame.value,memory,state);
        if(frame.continuation==Continuation::D3DXProgressOperation)discard_d3dx_progress(state,memory,frame.value);
        if(frame.continuation==Continuation::D3DCompileOperation)discard_d3d_compile(state,memory,frame.value);
        if(frame.continuation==Continuation::AutomationOperation)discard_automation(state,memory,frame.value);
        if(frame.continuation==Continuation::TypeLibraryInvoke)discard_type_library_invoke(state,memory,frame.value);
        if(frame.continuation==Continuation::TypeLibraryAddress)discard_type_library_address(state,memory,frame.value);
        if(frame.continuation==Continuation::MediaFoundationQuery)discard_media_foundation_query(frame.value,memory,state);
        if(frame.continuation==Continuation::ComOperation)discard_com_operation(state,memory,frame.value);
        if(frame.continuation==Continuation::OlePersistence)(void)free_heap(memory,frame.value,state);
        if(frame.continuation==Continuation::WinrtOperation)discard_winrt_operation(state,memory,frame.value);
        if(frame.continuation==Continuation::ComMarshalOperation)discard_com_marshal(state,memory,frame.value);
        if(frame.continuation==Continuation::SocketAccept)discard_socket_accept(state,memory,frame.value);
        if(frame.continuation==Continuation::ComAgileOperation)discard_com_agile(state,memory,frame.value);
        if(frame.continuation==Continuation::RecentDocument)discard_recent_document(state,memory,frame.value);
        if(frame.continuation==Continuation::ShellItemOperation)discard_shell_item(state,memory,frame.value);
        if(frame.continuation==Continuation::ComBindOperation)discard_com_bind(state,memory,frame.value);
        if(frame.continuation==Continuation::ComRotOperation)discard_com_rot(state,memory,frame.value);
        if(frame.continuation==Continuation::ComContextOperation)discard_com_context(state,memory,frame.value);
        if(frame.continuation==Continuation::OleDragLoop || frame.continuation==Continuation::OleDragTarget)discard_ole_drag(state,memory,frame.value,frame.continuation==Continuation::OleDragTarget);
        if(frame.continuation==Continuation::OleClipboardOperation)discard_ole_clipboard(state,memory,frame.value);
        if(frame.continuation==Continuation::ComProxyDispatch)discard_com_proxy_dispatch(state,memory,frame.value);
        if(frame.continuation==Continuation::ComErrorSet)discard_com_error_set(frame.value);
        if(frame.continuation==Continuation::RestrictedError)discard_restricted_error(state,memory,frame.value);
        if(frame.continuation==Continuation::WinrtOriginSetup || frame.continuation==Continuation::WinrtOriginFinish)discard_winrt_origin(state,memory,frame.value);
        if(frame.continuation==Continuation::GuiDragDetection)discard_gui_drag(memory,state,frame.value);
        if(frame.continuation==Continuation::GuiMoveSize)discard_gui_move_size(memory,state,frame.value);
        if(frame.continuation==Continuation::GuiMouseInput)gui_.mouse_inputs.erase(frame.value);
        if(frame.continuation==Continuation::GuiWindowPos)discard_gui_window_pos(memory,state,frame.value);
        if(frame.continuation==Continuation::MdiMoveOperation)discard_mdi_move(memory,state,frame.value);
        if(frame.continuation==Continuation::ThemeTextOperation)discard_theme_text(frame.value);
        if(frame.continuation==Continuation::StorageOperation)discard_storage(state,memory,frame.value);
        if(frame.continuation==Continuation::MsiOperation)discard_msi(state,memory,frame.value);
        if(frame.continuation==Continuation::EsentOperation)discard_esent(state,memory,frame.value);
        if(frame.continuation==Continuation::StorageCopyOperation)discard_storage_copy(state,memory,frame.value);
        if(frame.continuation==Continuation::DWriteOperation)discard_dwrite(frame.value,memory,state);
        if(frame.continuation==Continuation::StackWalkOperation)discard_stack_walk(frame.value,memory,state);
        if(frame.continuation==Continuation::SymbolFunctionEntry)discard_symbol_callback(frame.value);
        if(frame.continuation==Continuation::SymbolEvent || frame.continuation==Continuation::SymbolEventRetry){runtime_.symbol_event_returns.erase(frame.value);(void)free_heap(memory,frame.value,state);}
        if(frame.continuation==Continuation::MiniDumpOperation)discard_minidump(frame.value,memory,state);
        if(frame.continuation==Continuation::EtwCallback)discard_etw_callback(state,memory,frame.value);
        if(frame.continuation==Continuation::EtwProcess)discard_etw_process(state,memory,frame.value);
        if(frame.continuation==Continuation::PerflibOperation)discard_perflib(state,memory,frame.value);
        if(frame.continuation==Continuation::MciWait)discard_mci_wait(frame.value);
        if(frame.continuation==Continuation::DdeOperation)discard_dde(frame.value);
        if(frame.continuation==Continuation::GdiplusStream)discard_gdiplus_stream(state,memory,frame.value);
        if(frame.continuation==Continuation::FontPackage)discard_font_package(frame.value);
        if(frame.continuation==Continuation::WinUsbTransfer || frame.continuation==Continuation::WinUsbOverlapped)discard_winusb(frame.value);
        if(frame.continuation==Continuation::ComSpyOperation)discard_com_spy(state,memory,frame.value);
        if(frame.continuation==Continuation::DemangleOperation)discard_demangle(frame.value);
        if(frame.continuation==Continuation::Msvcp100Operation)discard_msvcp100(frame.value,state,memory);
        if(frame.continuation==Continuation::PolicyRetry)policy_sections_.erase(frame.value);
        if(frame.continuation==Continuation::BeepTone)discard_beep(frame.value);
        if(frame.continuation==Continuation::Eh4Operation)runtime_.eh4_operations.erase(frame.value);
        if(frame.continuation==Continuation::CrtLongjmp)runtime_.crt_jump_operations.erase(frame.value);
        if(frame.continuation==Continuation::MetafileEnumeration)finish_metafile_enumeration(state,memory,frame.value);
        if(frame.continuation==Continuation::SafeArrayOperation){const auto locks=memory.load(GuestAddress{frame.value+8},32);if(locks)memory.store(GuestAddress{frame.value+8},32,locks-1);}
        if(frame.continuation==Continuation::CrtAssertion || frame.continuation==Continuation::CrtFatalDialog || frame.continuation==Continuation::CertificateDecodeAllocation || frame.continuation==Continuation::AccessibleOperation || frame.continuation==Continuation::OleStreamCopy || frame.continuation==Continuation::GuiIntegerText || frame.continuation==Continuation::ReturnCallbackFreeHeap || frame.continuation==Continuation::GuiBusyResult || frame.continuation==Continuation::ReturnZeroFreeHeap || frame.continuation==Continuation::MetafileEnumeration || frame.continuation==Continuation::LocaleEnumeration || frame.continuation==Continuation::RegistryBooleanResult || frame.continuation==Continuation::ResourceEnumeration)(void)free_heap(memory,frame.value,state);
        if(frame.continuation==Continuation::GuiMenuInit || frame.continuation==Continuation::GuiMenuFinish){release_gui_scratch(memory,state,frame.hook.scratch);gui_.menu_tracks.erase(frame.value);}
        if(frame.continuation==Continuation::GuiSentMessage)cancel_gui_send(frame.value,995);
        if(frame.continuation==Continuation::GuiAsyncSend || frame.continuation==Continuation::GuiAsyncCallback)gui_.async_sends.erase(frame.value);
        if(frame.continuation==Continuation::GuiControlOperation)discard_gui_control(frame.value);
        if(frame.continuation==Continuation::GuiTextThunk)discard_gui_text_thunk(memory,state,frame.value);
        if(frame.continuation==Continuation::GuiGrayString)discard_gray_string(frame.value,memory,state);
        if(frame.continuation==Continuation::GuiCbtCreate || frame.continuation==Continuation::GuiCreationNcCreate ||
           frame.continuation==Continuation::GuiCreationNcCalc || frame.continuation==Continuation::GuiCreationCreate || frame.continuation==Continuation::GuiCreationFinish ||
           frame.continuation==Continuation::GuiCreationAbort)cancel_gui_creation(frame.value,memory,state);
        if(frame.continuation==Continuation::GuiHook && frame.hook.continuation==Continuation::GuiCbtCreate)cancel_gui_creation(frame.hook.value,memory,state);
        if(frame.continuation==Continuation::GuiCbtAction)cancel_gui_cbt_action(frame.value,memory,state);
        if(frame.continuation==Continuation::FontEnumeration)discard_font_enumeration(frame.value,memory,state);
        if(frame.continuation==Continuation::GuiHook && frame.hook.continuation==Continuation::GuiCbtAction)cancel_gui_cbt_action(frame.hook.value,memory,state);
        if(frame.continuation==Continuation::GuiHook && frame.hook.continuation==Continuation::GuiInputHook)cancel_gui_input_hook(frame.hook.type,frame.hook.value);
        if(frame.continuation==Continuation::GuiHook)release_gui_scratch(memory,state,frame.hook.scratch);
        if(frame.continuation==Continuation::InitOnce){
            const WindowsCall call(frame.saved,memory,4);auto& once=runtime_.once_initializations.at(call(0));once={};
            publish_once_cache(memory,call(0),once);
            memory.store(GuestAddress{call(0)},x86_?32:64,0);(void)free_heap(memory,frame.value,state);
        }
        if(frame.loader_notification_lock){release_loader_notification();publish_loader_lock(memory,peb_base_.value,x86_,thread_identifier(runtime_.loader_owner),runtime_.loader_depth);}
        runtime_.callbacks.pop_back();
    }
}
bool WindowsServices::reusable_sort_callback() const noexcept {
    if(x86_ || runtime_.callbacks.empty() || runtime_.sorts.empty())return false;
    const auto& frame=runtime_.callbacks.back();
    return frame.continuation==Continuation::Sort && frame.index==0 &&
        frame.callbacks.size()==1 && !frame.callbacks.front().user_mode_callback &&
        frame.shell_deliveries.empty() && !frame.loader_notification_lock && !frame.unwind_target;
}
std::optional<std::uint32_t> WindowsServices::resume_callback(GuestState& state, GuestMemory& memory) {
    if (runtime_.callbacks.empty()) throw HostCallFault("callback 返回沒有對應框架");
    auto& frame = runtime_.callbacks.back();
    if(frame.index<frame.callbacks.size())trace_gui_callback_boundary("return",frame.callbacks[frame.index],process_id(),threads_.current,runtime_.callbacks.size(),frame.index,state.reg(Gpr::Rax));
    auto callback_value=x86_ && frame.index<frame.callbacks.size() && frame.callbacks[frame.index].wide_result?(state.reg(Gpr::Rax)&UINT32_MAX)|((state.reg(Gpr::Rdx)&UINT32_MAX)<<32):state.reg(Gpr::Rax);
    if(frame.index<frame.callbacks.size() && frame.callbacks[frame.index].floating_result)
        callback_value=floating_callback_result(state,frame.callbacks[frame.index].floating_result,x86_);
    if(frame.gui_erase_window){finish_gui_erase_callback(frame,callback_value);frame.gui_erase_window=0;frame.gui_erase_clip.reset();}
    // 排序／搜尋在同一 API 呼叫中反覆使用相同比較器。保留其父狀態與
    // 參數容器，下一次進入才一次還原 GuestState；巢狀呼叫仍另建框架。
    // GUI／Shell、Win32 SEH 及 unwind 特殊框架沿用一般生命週期。
    if(reusable_sort_callback())return advance_sort(state,memory,callback_value,true);
    // 只在前一個解構已返回時才讀取表尾，保留回呼中新登錄及巢狀 _cexit 的順序。
    // 這裡沿用單筆框架和完整的進入檢查，每次依當前的 GUI 登錄重新分類。
    if(frame.continuation==Continuation::CrtExit && detail::reusable_exit_frame(runtime_,frame,x86_,exceptions_.stack.size())){
        auto& pending=detail::exit_chain_table(runtime_,frame.value);
        auto& call=frame.callbacks.front();
        call.target=pending.back();
        pending.pop_back();
        classify_callback(call,frame.continuation);
        try{enter_callback(state,memory);}
        catch(...){state=frame.saved;runtime_.callbacks.pop_back();throw;}
        return std::nullopt;
    }
    if (frame.continuation == Continuation::InitTerm || frame.continuation == Continuation::InitTermE) {
        if(frame.continuation == Continuation::InitTermE && static_cast<std::uint32_t>(callback_value))frame.value=static_cast<std::uint32_t>(callback_value);
        else {
            // 每個 initializer 結束後才讀取下一項，保留其修改後續表格的效果。
            const unsigned unit=x86_?4U:8U;
            while(frame.initializer_next<frame.initializer_end){
                const auto target=memory.load(GuestAddress{frame.initializer_next},static_cast<std::uint8_t>(unit*8));
                frame.initializer_next+=unit;
                if(target){frame.callbacks[0].target=target;frame.index=0;enter_callback(state,memory);return std::nullopt;}
            }
        }
        frame.index=frame.callbacks.size();
    }
    else if(frame.continuation==Continuation::ConsoleControl && static_cast<std::uint32_t>(callback_value)){frame.value=1;frame.index=frame.callbacks.size();}
    else if(frame.continuation==Continuation::ReturnUntilFailure && (static_cast<std::uint32_t>(callback_value)&0x80000000U))frame.index=frame.callbacks.size();
    else if((frame.continuation==Continuation::ReturnUntilFalse || frame.continuation==Continuation::MonitorEnumeration || frame.continuation==Continuation::DirectInputEnumeration || frame.continuation==Continuation::WindowEnumeration || frame.continuation==Continuation::MetafileEnumeration || frame.continuation==Continuation::LocaleEnumeration || frame.continuation==Continuation::ResourceEnumeration || frame.continuation==Continuation::AcmEnumeration || frame.continuation==Continuation::SymbolEnumeration) && !static_cast<std::uint32_t>(callback_value))frame.index=frame.callbacks.size();
    else if (frame.index < frame.callbacks.size()) ++frame.index;
    if(frame.continuation==Continuation::WindowEnumeration)while(frame.index<frame.callbacks.size() && !gui_.windows.contains(frame.callbacks[frame.index].arguments[0]) && !shared_gui_window(frame.callbacks[frame.index].arguments[0],false))++frame.index;
    if (frame.index < frame.callbacks.size()) { enter_callback(state, memory); return std::nullopt; }
    // 框架即將離開堆疊；移交其參數與保留資源，無需配置並複製容器。
    const auto finished = std::move(frame); runtime_.callbacks.pop_back(); state = finished.saved;
    finish_shell_callbacks(memory,finished);
    if(finished.continuation==Continuation::GuiClipboardNotification){last_error_=static_cast<std::uint32_t>(finished.value);return std::nullopt;}
    if(finished.continuation==Continuation::UnwindConsolidate){
        if(!finished.unwind_target)throw HostCallFault("unwind consolidation 缺少目標 CONTEXT");
        memory.check(GuestAddress{callback_value},1,Access::Execute);
        state=*finished.unwind_target;state.rip=GuestAddress{callback_value};
        if(finished.value>exceptions_.stack.size())throw HostCallFault("unwind consolidation 例外深度不符");
        exceptions_.stack.resize(static_cast<std::size_t>(finished.value));sync_msvc_uncaught(memory);return std::nullopt;
    }
    if(finished.continuation==Continuation::CrtAssertion || finished.continuation==Continuation::CrtFatalDialog){
        (void)free_heap(memory,finished.value,state);
        if(finished.continuation==Continuation::CrtAssertion){
            if(callback_value==5){complete_call(state,memory,0);return std::nullopt;}
            if(callback_value==4){
                // Retry 的斷點續行位址是斷言的實際呼叫端，讓例外派送直接沿用其堆疊。
                state.rip=resolve("kernel32.dll","DebugBreak");return std::nullopt;
            }
        }
        if(finished.continuation==Continuation::CrtAssertion)return invoke_runtime(state,memory,{"crt","abort",0});
        return finish_process(state,memory,255);
    }
    if(finished.continuation==Continuation::GuiBeginPaint){
        const unsigned unit=x86_?4U:8U;
        const auto dc=memory.load(GuestAddress{finished.value},x86_?32:64);
        if(dc<0x10000000 || !gui_.windows.contains(dc-0x10000000)){last_error_=1400;complete_call(state,memory,0);return std::nullopt;}
        gui_.windows.at(dc-0x10000000).erasing=false;
        memory.store(GuestAddress{finished.value+unit},32,callback_value?0:1);
        complete_call(state,memory,dc);return std::nullopt;
    }
    if(finished.continuation==Continuation::GuiOpenIcon){
        if(!callback_value || !gui_.windows.contains(finished.value)){complete_call(state,memory,0);return std::nullopt;}
        start_callbacks(state,memory,{{resolve("user32.dll","ShowWindow").value,{finished.value,9}}},Continuation::Return,1);return std::nullopt;
    }
    if(finished.continuation==Continuation::NtCloseResult){
        complete_call(state,memory,callback_value?0U:last_error_==6?0xc0000008U:last_error_==5?0xc0000022U:0xc0000001U);return std::nullopt;
    }
    if(finished.loader_notification_lock){release_loader_notification();publish_loader_lock(memory,peb_base_.value,x86_,thread_identifier(runtime_.loader_owner),runtime_.loader_depth);}
    // 同後端巢狀執行由呼叫端繼續完成原操作；此時只恢復狀態與回呼結果。
    if(finished.continuation==Continuation::FunctionTableLookup || finished.continuation==Continuation::ExceptionFunctionLookup || finished.continuation==Continuation::CapturePreviousContext)
        return finish_function_lookup(state,memory,finished.continuation,callback_value);
    if(finished.continuation==Continuation::NestedResult){
        if(finished.value)return service_callback::resume(this,threads_.current,finished.value,state,callback_value);
        state.reg(Gpr::Rax)=callback_value;
        return std::nullopt;
    }
    if(finished.continuation==Continuation::D3DXProgressOperation)return resume_d3dx_progress(state,memory,finished.value,static_cast<std::uint32_t>(callback_value));
    if(finished.continuation==Continuation::D3DCompileOperation)return resume_d3d_compile(state,memory,finished.value,static_cast<std::uint32_t>(callback_value));
    if(finished.continuation==Continuation::AutomationOperation)return resume_automation(state,memory,finished.value,static_cast<std::uint32_t>(callback_value));
    if(finished.continuation==Continuation::TypeLibraryInvoke)return resume_type_library_invoke(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::TypeLibraryAddress)return resume_type_library_address(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::MediaFoundationQuery)return resume_media_foundation_query(state,memory,finished.value,static_cast<std::uint32_t>(callback_value));
    if(finished.continuation==Continuation::TaskDialogOperation)return resume_task_dialog(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::ComOperation)return resume_com_operation(state,memory,finished.value,static_cast<std::uint32_t>(callback_value));
    if(finished.continuation==Continuation::NativeOperation)return resume_nt_native(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::NativeV8Operation)return resume_native_v8(state,memory,static_cast<std::uint32_t>(finished.value),static_cast<std::uint32_t>(callback_value));
    if(finished.continuation==Continuation::WinrtOperation)return resume_winrt_operation(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::ComMarshalOperation)return resume_com_marshal(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::SocketAccept)return resume_socket_accept(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::ComAgileOperation)return resume_com_agile(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::RecentDocument)return resume_recent_document(state,memory,finished.value,static_cast<std::uint32_t>(callback_value));
    if(finished.continuation==Continuation::ShellItemOperation)return resume_shell_item(state,memory,finished.value,static_cast<std::uint32_t>(callback_value));
    if(finished.continuation==Continuation::ComBindOperation)return resume_com_bind(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::ComRotOperation)return resume_com_rot(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::ComContextOperation)return resume_com_context(state,memory,finished.value);
    if(finished.continuation==Continuation::OleDragLoop)return resume_ole_drag(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::OleDragTarget)return resume_ole_drag_target(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::ComProxyDispatch)return resume_com_proxy_dispatch(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::ComErrorSet)return resume_com_error_set(state,memory,finished.value);
    if(finished.continuation==Continuation::ComErrorRetire)return resume_com_error_retire(state,memory);
    if(finished.continuation==Continuation::RestrictedError)return resume_restricted_error(state,memory,finished.value,static_cast<std::uint32_t>(callback_value));
    if(finished.continuation==Continuation::WinrtOriginSetup || finished.continuation==Continuation::WinrtOriginFinish)return resume_winrt_origin(state,memory,finished.value,static_cast<std::uint32_t>(callback_value),finished.continuation==Continuation::WinrtOriginSetup);
    if(finished.continuation==Continuation::GuiDragDetection)return resume_gui_drag(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::StorageOperation)return resume_storage(state,memory,finished.value,static_cast<std::uint32_t>(callback_value));
    if(finished.continuation==Continuation::MsiOperation)return resume_msi(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::EsentOperation)return resume_esent(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::StorageCopyOperation)return resume_storage_copy(state,memory,finished.value,static_cast<std::uint32_t>(callback_value));
    if(finished.continuation==Continuation::DWriteOperation)return resume_dwrite(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::StackWalkOperation)return resume_stack_walk(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::SymbolFunctionEntry)return resume_symbol_callback(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::MiniDumpOperation)return resume_minidump(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::EtwCallback)return resume_etw_callback(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::EtwProcess)return resume_etw_process(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::PerflibOperation)return resume_perflib(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::MciWait)return resume_mci_wait(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::DdeOperation)return resume_dde(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::GdiplusStream)return resume_gdiplus_stream(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::KernelRequest)return resume_kernel_request(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::FontPackage)return resume_font_package(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::WinUsbTransfer || finished.continuation==Continuation::WinUsbOverlapped)return resume_winusb(state,memory,finished.value,finished.continuation==Continuation::WinUsbOverlapped);
    if(finished.continuation==Continuation::ComSpyOperation)return resume_com_spy(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::CertificateFind)return resume_certificate_find(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::CertificateDecodeAllocation)return resume_certificate_decode(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::DemangleOperation)return resume_demangle(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::Msvcp100Operation)return resume_msvcp100(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::PolicyRetry)return std::nullopt; // Sleep 後從原 API 入口重試，不累積 callback 堆疊。
    if(finished.continuation==Continuation::BeepTone)return finish_beep(state,memory,finished.value,static_cast<std::uint32_t>(callback_value));
    if(finished.continuation==Continuation::Eh4Operation)return resume_eh4(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::CrtLongjmp)return resume_x86_longjmp(state,memory,finished.value);
    if(finished.continuation==Continuation::CrtNewResult){complete_call(state,memory,static_cast<std::uint32_t>(callback_value)!=0);return std::nullopt;}
    if(finished.continuation==Continuation::CrtNewRetry){
        // 還原原 API 入口後交回引擎重試；不累積宿主／客體 callback 堆疊。
        // handler 可釋放配置、切換執行緒或修改下一次失敗時使用的 handler／mode。
        if(static_cast<std::uint32_t>(callback_value))return std::nullopt;
        memory.store(GuestAddress{runtime_.errno_cell},32,12);complete_call(state,memory,0);return std::nullopt;
    }
    if(finished.continuation==Continuation::CrtInvalidNewMode){
        memory.store(GuestAddress{runtime_.errno_cell},32,22);complete_call(state,memory,UINT32_MAX);return std::nullopt;
    }
    if(finished.continuation==Continuation::GuiSendTimeout){
        const WindowsCall call(state,memory,7);const bool destroyed=(static_cast<std::uint32_t>(call(4))&0x20U) && call(0)!=0xffff && !gui_.windows.contains(call(0));
        if(destroyed)last_error_=1400;
        if(call(6))memory.store(GuestAddress{call(6)},x86_?32:64,destroyed?0:callback_value);
        complete_call(state,memory,destroyed?0:1);return std::nullopt;
    }
    if(finished.continuation==Continuation::UserApc){
        if(dispatch_user_apc(state,memory,finished.value))return std::nullopt;
        if(finished.value!=UINT64_MAX){if(!finished.value)last_error_=0xc0;complete_call(state,memory,finished.value);}return std::nullopt;
    }
    if(native_apc_continuation(finished.continuation)){
        // APC 的 CONTEXT 屬於客體；修改後的續行與 NtContinue 共用清理契約。
        const auto restored=read_context(memory,finished.value,finished.saved);
        restore_user_context(state,memory,restored);
        const bool completion_error=finished.continuation==Continuation::NativeApcIoError;
        if(!dispatch_user_apc(state,memory,UINT64_MAX,completion_error) && completion_error)last_error_=0xc0;
        return std::nullopt;
    }
    if(finished.continuation==Continuation::GuiIntegerText){
        const WindowsCall call(state,memory,4);const auto& message=finished.callbacks.front();const auto capacity=message.arguments[2];
        const auto copied=std::min<std::uint64_t>(static_cast<std::uint32_t>(callback_value),capacity-1);
        std::u16string text;for(std::uint64_t i=0;i<copied;++i){const auto c=static_cast<char16_t>(memory.load(GuestAddress{finished.value+i*2},16));if(!c)break;text.push_back(c);}
        (void)free_heap(memory,finished.value,state);
        if(text.size()==capacity-1){
            // 先取得完整文字，避免將遭截斷的溢位值或大量前導空白誤判為有效整數。
            const auto scratch=capacity<=memory.limit()/4?allocate_heap(memory,capacity*4):0;
            if(!scratch){last_error_=8;complete_call(state,memory,0);return std::nullopt;}
            start_callbacks(state,memory,{{message.target,{message.arguments[0],13,capacity*2,scratch}}},Continuation::GuiIntegerText,scratch);return std::nullopt;
        }
        std::size_t i=0;while(i<text.size() && (text[i]==u' ' || (text[i]>=u'\t' && text[i]<=u'\r')))++i;
        bool negative=false;if(i<text.size() && (text[i]==u'-' || text[i]==u'+')){negative=text[i]==u'-';if(!negative || call(3))++i;}
        const auto begin=i;const std::uint64_t limit=call(3)?(negative?UINT64_C(2147483648):UINT64_C(2147483647)):UINT64_C(4294967295);
        std::uint64_t value=0;bool overflow=false;
        for(;i<text.size() && text[i]>=u'0' && text[i]<=u'9';++i){const auto digit=static_cast<unsigned>(text[i]-u'0');if(value>(limit-digit)/10)overflow=true;else if(!overflow)value=value*10+digit;}
        const bool valid=i>begin && !overflow;if(valid && call(2))memory.store(GuestAddress{call(2)},32,1);
        complete_call(state,memory,valid?static_cast<std::uint32_t>(negative?UINT64_C(0)-value:value):0);return std::nullopt;
    }
    if(finished.continuation==Continuation::DirectInputEnumeration){finish_dinput_enumeration(finished.value,memory,state);complete_call(state,memory,0);return std::nullopt;}
    if(finished.continuation==Continuation::WindowEnumeration){complete_call(state,memory,static_cast<std::uint32_t>(callback_value)!=0);return std::nullopt;}
    if(finished.continuation==Continuation::ResourceEnumeration){
        if(finished.value)(void)free_heap(memory,finished.value,state);
        const bool success=static_cast<std::uint32_t>(callback_value)!=0;
        if(!success)last_error_=15106;
        complete_call(state,memory,success);return std::nullopt;
    }
    if(finished.continuation==Continuation::RegistryBooleanResult){
        (void)free_heap(memory,finished.value,state);const auto error=static_cast<std::uint32_t>(callback_value);
        if(error)last_error_=error;complete_call(state,memory,error?0:1);return std::nullopt;
    }
    if(finished.continuation==Continuation::LocaleEnumeration){(void)free_heap(memory,finished.value,state);complete_call(state,memory,1);return std::nullopt;}
    // ACM 列舉（acmDriverEnum／acmFormat*Enum）：釋放每項回呼的詳細資料暫存，回傳 MMSYSERR_NOERROR。
    if(finished.continuation==Continuation::AcmEnumeration){if(finished.value)(void)free_heap(memory,finished.value,state);complete_call(state,memory,0);return std::nullopt;}
    if(finished.continuation==Continuation::MetafileEnumeration){finish_metafile_enumeration(state,memory,finished.value);(void)free_heap(memory,finished.value,state);complete_call(state,memory,static_cast<std::uint32_t>(callback_value)!=0);return std::nullopt;}
    if(finished.continuation==Continuation::SafeArrayOperation){const auto locks=memory.load(GuestAddress{finished.value+8},32);if(locks)memory.store(GuestAddress{finished.value+8},32,locks-1);complete_call(state,memory,0);return std::nullopt;}
    if(finished.continuation==Continuation::AccessibleOperation)return resume_accessible(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::OleStreamCopy)return resume_ole_stream_copy(state,memory,finished.value,static_cast<std::uint32_t>(callback_value));
    if(finished.continuation==Continuation::OlePersistence)return resume_ole_persistence(state,memory,finished.value,static_cast<std::uint32_t>(callback_value));
    if(finished.continuation==Continuation::PrintAbort)return resume_printing(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::FiberDelete){destroy_fiber(state,memory,finished.value);complete_call(state,memory,0);return std::nullopt;}
    if(finished.continuation==Continuation::ThemeTextOperation)return finish_theme_text(state,memory,finished,callback_value);
    if(finished.continuation==Continuation::MdiMoveOperation)return resume_mdi_move(state,memory,finished,callback_value);
    if(finished.continuation==Continuation::ReturnCallbackFreeHeap){(void)free_heap(memory,finished.value,state);complete_call(state,memory,callback_value);return std::nullopt;}
    // EnumDisplayMonitors：回呼回 FALSE 即停止，回傳最後一次回呼結果並釋放各螢幕矩形。
    if(finished.continuation==Continuation::MonitorEnumeration){(void)free_heap(memory,finished.value,state);complete_call(state,memory,static_cast<std::uint32_t>(callback_value)!=0);return std::nullopt;}
    if(finished.continuation==Continuation::ReturnZeroFreeHeap){(void)free_heap(memory,finished.value,state);complete_call(state,memory,0);return std::nullopt;}
    // DbgHelp 的符號／模組列舉：回呼回 FALSE 只停止列舉，函式仍回傳 TRUE；釋放傳給回呼的名稱與 SYMBOL_INFO 區塊。
    if(finished.continuation==Continuation::SymbolEnumeration){(void)free_heap(memory,finished.value,state);complete_call(state,memory,1);return std::nullopt;}
    // SymRegisterCallback 事件：還原原本的回傳值，或回到 API 入口重新執行查詢。
    if(finished.continuation==Continuation::SymbolEvent || finished.continuation==Continuation::SymbolEventRetry)return finish_symbol_events(state,memory,finished.value,finished.continuation==Continuation::SymbolEventRetry);
    if(finished.continuation==Continuation::GuiWinEvent){if(finished.value)return advance_gui_modal(state,memory,finished.value);return std::nullopt;}
    if(finished.continuation==Continuation::GuiMouseInput)return resume_gui_mouse(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::GuiMoveSize)return resume_gui_move_size(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::RegisteredWait)return resume_registered_wait(state,memory);
    if(finished.continuation==Continuation::ServiceMain || finished.continuation==Continuation::ServiceControl)return resume_guest_service(state,memory,finished.value,finished.continuation==Continuation::ServiceMain);
    if(finished.continuation==Continuation::GuiHook || finished.continuation==Continuation::GuiMsgFilterSystem)return resume_gui_hook(state,memory,finished,callback_value);
    if(finished.continuation==Continuation::GuiCbtCreate || finished.continuation==Continuation::GuiCreationNcCreate ||
       finished.continuation==Continuation::GuiCreationNcCalc || finished.continuation==Continuation::GuiCreationCreate || finished.continuation==Continuation::GuiCreationFinish ||
       finished.continuation==Continuation::GuiCreationAbort)return resume_gui_creation(state,memory,finished,callback_value);
    if(finished.continuation==Continuation::FileTransfer)return advance_file_transfer(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::PageSetupStart || finished.continuation==Continuation::PageSetupResult || finished.continuation==Continuation::PageSetupHook || finished.continuation==Continuation::PageSetupPaint)return resume_page_setup(state,memory,finished,callback_value);
    if(finished.continuation==Continuation::PrintDialogOperation)return resume_print_dialog(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::PrintPropertyPageOperation)return resume_property_page(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::GuiPropertySheet)return resume_property_sheet(state,memory,finished,callback_value);
    if(finished.continuation==Continuation::GuiBusyHook || finished.continuation==Continuation::GuiBusyResult)return resume_gui_busy(state,memory,finished,callback_value);
    if(finished.continuation==Continuation::GuiDialogProc)return resume_gui_dialog(state,memory,finished,callback_value);
    if(finished.continuation==Continuation::GuiCbtAction)return resume_gui_cbt_action(state,memory,finished,callback_value);
    if(finished.continuation==Continuation::FontEnumeration)return resume_font_enumeration(state,memory,finished,callback_value);
    if(finished.continuation==Continuation::ModuleOperation)return resume_module_operation(state,memory,finished,callback_value);
    if(finished.continuation==Continuation::MsvcCopy || finished.continuation==Continuation::MsvcUnwind || finished.continuation==Continuation::MsvcCatch || finished.continuation==Continuation::MsvcDestroy || finished.continuation==Continuation::MsvcTranslate)return resume_msvc(state,memory,finished,callback_value);
    if(finished.continuation==Continuation::OleClipboardOperation)return resume_ole_clipboard(state,memory,finished.value,callback_value);
    if(finished.continuation==Continuation::OleVariantClear || finished.continuation==Continuation::OleVariantCopy || finished.continuation==Continuation::OleReleaseStgMedium)return resume_ole(state,memory,finished);
    if(finished.continuation==Continuation::ConsoleControl){if(!finished.value)return finish_process(state,memory,0xc000013aU);state.reg(Gpr::Rax)=0;return std::nullopt;}
    if (finished.continuation == Continuation::ThreadExit) return finish_thread(state, memory, static_cast<std::uint32_t>(finished.value));
    if (finished.continuation == Continuation::Sort) return advance_sort(state, memory, callback_value);
    if(finished.continuation==Continuation::InitOnce){
        const WindowsCall call(state,memory,4);const std::uint8_t width=x86_?32:64;
        auto& once=runtime_.once_initializations.at(call(0));
        const auto context=memory.load(GuestAddress{finished.value},width);(void)free_heap(memory,finished.value,state);
        const bool success=static_cast<std::uint32_t>(callback_value)!=0 && !(context&3);
        once.owner=0;once.complete=success;once.context=success?context:0;
        memory.store(GuestAddress{call(0)},width,success?context|2:0);
        publish_once_cache(memory,call(0),once);
        if(success && call(3))memory.store(GuestAddress{call(3)},width,context);
        if(callback_value && (context&3))last_error_=87;
        complete_call(state,memory,success);return std::nullopt;
    }
    if (finished.continuation == Continuation::OnExitTable) return invoke_runtime(state,memory,{"crt","_execute_onexit_table",1});
    if (finished.continuation == Continuation::CrtExit) {
        auto& pending=detail::exit_chain_table(runtime_,finished.value);
        if (!pending.empty()) {
            const auto target = pending.back(); pending.pop_back();
            start_callbacks(state, memory, {{target, {}}}, Continuation::CrtExit, finished.value); return std::nullopt;
        }
        if(!(finished.value&(UINT64_C(1)<<33)))(void)flush_crt_streams(memory);
        if (finished.value >> 32) return finish_process(state, memory, static_cast<std::uint32_t>(finished.value));
        complete_call(state,memory,0); return std::nullopt;
    }
    if (finished.continuation == Continuation::GuiModalSystemFilter || finished.continuation == Continuation::GuiModalFilter || finished.continuation == Continuation::GuiModalInit || finished.continuation == Continuation::GuiModalDispatch || finished.continuation == Continuation::GuiModalEnd || finished.continuation == Continuation::GuiDialogInit || finished.continuation == Continuation::GuiNcCreate || finished.continuation == Continuation::GuiCreate || finished.continuation == Continuation::GuiCreateShow || finished.continuation == Continuation::GuiDestroy || finished.continuation == Continuation::GuiDestroyDefault)
        return resume_gui(state, memory, finished, callback_value);
    if (finished.continuation == Continuation::GuiMenuInit || finished.continuation == Continuation::GuiMenuFinish) return resume_menu(state, memory, finished, callback_value);
    if(finished.continuation==Continuation::GuiGrayString)return resume_gray_string(state,memory,finished,callback_value);
    if (finished.continuation == Continuation::GuiSentMessage) return resume_gui_send(state,memory,finished,callback_value);
    if(finished.continuation==Continuation::GuiAsyncSend || finished.continuation==Continuation::GuiAsyncCallback)return resume_gui_async(state,memory,finished,callback_value);
    if(finished.continuation==Continuation::GuiWaitMessage){complete_call(state,memory,1);return std::nullopt;}
    if (finished.continuation == Continuation::GuiControlOperation) return resume_gui_control(state,memory,finished,callback_value);
    if(finished.continuation==Continuation::GuiTextThunk)return resume_gui_text_thunk(state,memory,finished,callback_value);
    if (finished.continuation == Continuation::GuiWindowPos) {
        try {return finish_gui_window_pos(state,memory,finished.value);}
        catch(...) {discard_gui_window_pos(memory,state,finished.value);throw;}
    }
    if(finished.continuation==Continuation::UnhandledFilter){
        const auto value=static_cast<std::uint32_t>(callback_value);
        if(value!=0 && value!=1 && value!=UINT32_MAX)throw HostCallFault("UnhandledExceptionFilter 回傳值不合法");
        complete_call(state,memory,value?value:1);return std::nullopt;
    }
    if (finished.continuation == Continuation::Exception) return resume_exception(state, memory, callback_value);
    if (finished.continuation == Continuation::ContinueException) {
        if (exceptions_.stack.empty()) throw HostCallFault("繼續例外 callback 缺少派送狀態");
        const auto& dispatch=exceptions_.stack.back();
        state=x86_ ? read_exception_context(memory,dispatch.context,dispatch.original)
                   : read_context(memory,dispatch.context,finished.saved);
        if(state.reg(Gpr::Rsp)<256 && std::getenv("X64ARM_TRACE_FAULT_MEMORY"))
            std::fprintf(stderr,"[continue_handler_invalid_stack] thread=%llu code=0x%x context=0x%llx original_rip=0x%llx original_rsp=0x%llx new_rip=0x%llx\n",
                static_cast<unsigned long long>(threads_.current),dispatch.code,static_cast<unsigned long long>(dispatch.context),
                static_cast<unsigned long long>(dispatch.original.rip.value),static_cast<unsigned long long>(dispatch.original.reg(Gpr::Rsp)),
                static_cast<unsigned long long>(state.rip.value));
        resume_api_exception_boundary(state,dispatch);
        exceptions_.stack.pop_back();sync_msvc_uncaught(memory);return std::nullopt;
    }
    if (finished.continuation == Continuation::SehFilter) return seh_filter_result(state, memory, callback_value);
    if (finished.continuation == Continuation::SehFinally) return seh_finally_result(state, memory);
    if (finished.continuation == Continuation::Startup){(void)dispatch_user_apc(state,memory,UINT64_MAX);return std::nullopt;}
    if (finished.continuation == Continuation::Exit) {
        record_job_exit(static_cast<std::uint32_t>(finished.value));
        (void)emit_debug_event(state,memory,debugger::ExitProcess{static_cast<std::uint32_t>(finished.value)});
        return static_cast<std::uint32_t>(finished.value);
    }
    complete_call(state,memory,(finished.continuation == Continuation::ReturnCallback || finished.continuation == Continuation::ReturnUntilFailure) ? callback_value : finished.value);
    return std::nullopt;
}
namespace {
void append_process_detach_callbacks(RuntimeState& runtime, std::vector<GuestCallback>& callbacks) {
    // 直接要求載入器關閉及程序退出共用通知狀態，嵌套退出不可重送同一批通知。
    if (!runtime.loader_shutdown) {
        for (const auto target : runtime.image.tls_callbacks)
            callbacks.push_back({target, {runtime.image.base, 0, 0}, true});
    }
    for (auto it = runtime.module_order.rbegin(); it != runtime.module_order.rend(); ++it) {
        auto& module = runtime.loaded_modules.at(*it);
        if (!module.attached) continue;
        // PE 的 TLS 保留參數恆為零。程序終止時的非空指標只傳給 DllMain。
        for (const auto target : module.image.tls_callbacks)
            callbacks.push_back({target, {*it, 0, 0}, true});
        if (module.image.entry) callbacks.push_back({module.image.entry, {*it, 0, 1}, false, true});
        module.attached = false;
    }
    runtime.loader_shutdown = true;
}
}
std::optional<std::uint32_t> WindowsServices::finish_process(GuestState& state, GuestMemory& memory, std::uint32_t code) {
    if(code && code!=0xc0000409U)report_crt_fast_fail(state,memory,"ExitProcess"); // 非 0 自行結束：回溯客體堆疊。
    // 診斷（X64ARM_TRACE_THREAD_LIFE=1）：結束碼 0 也記下發起結束的執行緒與堆疊上的主程式位址；重新進入的結束入口不重複記錄。
    if(state.rip!=process_exit_retry_)detail::trace_process_exit(state,memory,x86_,runtime_.image.base,runtime_.image.size,threads_.current,code,"ExitProcess");
    // CRT callback 已可能從框架堆疊移除；以獨立入口保存退出碼，不能重跑 callback_return_。
    state.rip = process_exit_retry_; state.reg(Gpr::Rcx) = code;
    if (await_loader(state, memory)) return std::nullopt;
    // ExitProcess 的卸載回呼必須看得到其他執行緒已結束、互斥鎖已放棄。
    // 沿用強制終止的協調入口，不能執行其他執行緒的 FLS 或 DLL_THREAD_DETACH。
    if(!runtime_.exiting && threads_.items.size()>1){
        bool pending=false;
        for(auto& [id,peer]:threads_.items){
            if(id==threads_.current || peer.status==ThreadStatus::Exited)continue;
            detail::prepare_forced_thread_stop(peer,code,GuestAddress{callback_return_.value+0xa0});
            pending=true;
        }
        if(pending){
            runtime_.exiting=true;
            auto& caller=threads_.items.at(threads_.current);
            caller.status=ThreadStatus::Waiting;
            caller.wait={};
            caller.wait.kind=ThreadWaitKind::LoaderRetry;
            schedule(state,memory);
            return std::nullopt;
        }
    }
    std::vector<GuestCallback> callbacks;
    msvcp_tss::append_destructors(x86_,runtime_,memory,callbacks);
    for (std::size_t i = 0; i < runtime_.fls_used.size(); ++i) {
        if (runtime_.fls_used[i] && runtime_.fls_values[i] && runtime_.fls_callbacks[i]) callbacks.push_back({runtime_.fls_callbacks[i], {runtime_.fls_values[i]}});
        runtime_.fls_values[i] = 0;
    }
    sync_current_fls_mirror(memory);
    const bool first_shutdown = !runtime_.loader_shutdown;
    append_process_detach_callbacks(runtime_,callbacks);
    if(x86_ && first_shutdown && runtime_.modules.contains("msvcrtd.dll")){
        const auto flags=builtin_constant_address("msvcrtd.dll","_crtDbgFlag");
        if(flags.value && (memory.load(flags,32)&32)){
            const auto base=crt_output_format::image_address(true);
            callbacks.push_back({base+runtime_.builtin_images.at(base).export_names.at("debug_dump_leaks"),{}});
        }
    }
    if (callbacks.empty()) {record_job_exit(code);(void)emit_debug_event(state,memory,debugger::ExitProcess{code});return code;}
    runtime_.exiting = true;
    start_loader_callbacks(state, memory, std::move(callbacks), Continuation::Exit, code); return std::nullopt;
}
void WindowsServices::set_tls_allocation(GuestMemory& memory,std::size_t index,bool used) {
    // Alloc／Free 為協調生命週期邊界，所有 resident worker 在恢復前看見相同配置狀態。
    // 先發布客體鏡像再更新 provider；鏡像寫入若故障，不留下只改了宿主的半套狀態。
    if(guest_tls_bitmap_.value){
        const auto address=GuestAddress{guest_tls_bitmap_.value+index/8};
        const auto previous=memory.load(address,8),mask=UINT64_C(1)<<(index%8);
        memory.store(address,8,used?previous|mask:previous&~mask);
    }
    runtime_.tls_used[index]=used;
}
// CRT 的無效參數／watson 路徑最終以 0xC0000409 結束程序；一次性記錄呼叫者返回位址與模組，供多核平行模式的
// fail-fast 定位（不改變行為）。
void WindowsServices::report_crt_fast_fail(const GuestState& state,GuestMemory& memory,std::string_view symbol,bool at_interrupt){
    std::uint64_t caller=state.rip.value;
    if(!at_interrupt)try{caller=memory.load(GuestAddress{state.reg(Gpr::Rsp)},x86_?32:64);}catch(const MemoryFault&){caller=0;}
    const auto* image=module_image(caller,true);
    std::fprintf(stderr,"crt_fast_fail pid=%u symbol=%.*s caller=0x%llx module=%s offset=0x%llx thread=%llu\n",process_id(),static_cast<int>(symbol.size()),symbol.data(),
        static_cast<unsigned long long>(caller),image?utf16_to_utf8(image->path).c_str():"?",static_cast<unsigned long long>(image?caller-image->base:0),static_cast<unsigned long long>(threads_.current));
    // 失敗退出可能在兩次週期快照之間發生，保留該程序最後已完成的等待。
    if(const auto* directory=std::getenv("X64ARM_TRACE_THREAD_DUMP");directory && *directory){
        const auto path=std::filesystem::path(directory)/("threads-"+std::to_string(process_id())+".log");
        if(auto* out=std::fopen(path.string().c_str(),"a")){
            std::fprintf(out,"thread_dump failure symbol=%.*s thread=%llu\n",static_cast<int>(symbol.size()),symbol.data(),static_cast<unsigned long long>(threads_.current));
            trace_guest_thread_waits(out);
            std::fclose(out);
        }
    }
    if(!caller)return;
    // x86 無通用 unwind metadata；只沿單調向上的 EBP chain 讀取最多 16 層。
    // 省略 frame pointer 或鏈已損壞時停止，不把任意堆疊資料冒充返回位址。
    if(x86_){
        auto frame=state.reg(Gpr::Rbp)&UINT64_C(0xffffffff),previous=state.reg(Gpr::Rsp)&UINT64_C(0xffffffff);
        for(unsigned depth=0;depth<16;++depth){
            if((frame&3U) || frame<previous || frame>UINT32_MAX-8U || frame-previous>1024U*1024U)break;
            try{
                const auto next=memory.load(GuestAddress{frame},32),pc=memory.load(GuestAddress{frame+4},32);
                const auto* frame_image=module_image(pc,true);if(!frame_image)break;
                std::fprintf(stderr,"crt_fast_fail_frame pid=%u depth=%u module=%s offset=0x%llx ebp=0x%llx\n",process_id(),depth,utf16_to_utf8(frame_image->path).c_str(),
                    static_cast<unsigned long long>(pc-frame_image->base),static_cast<unsigned long long>(frame));
                previous=frame+8;frame=next;
            }catch(const MemoryFault&){break;}
        }
        return;
    }
    // x64：依 PE unwind 資訊回溯最多 16 層。
    // int 29h 沒有 CALL 壓入的返回位址，第一層直接從中斷指令回溯。
    GuestState walk=state;walk.rip=GuestAddress{caller};if(!at_interrupt)walk.reg(Gpr::Rsp)+=8;
    for(unsigned depth=0;depth<16;++depth){
        const auto* frame=module_image(walk.rip.value,true);if(!frame)break;
        std::fprintf(stderr,"crt_fast_fail_frame pid=%u depth=%u module=%s offset=0x%llx\n",process_id(),depth,utf16_to_utf8(frame->path).c_str(),
            static_cast<unsigned long long>(walk.rip.value-frame->base));
        try{const auto old_sp=walk.reg(Gpr::Rsp);walk=virtual_unwind(memory,*frame,walk.rip.value,walk,0).caller;if(walk.reg(Gpr::Rsp)<=old_sp)break;}
        catch(const MemoryFault&){break;}catch(const HostCallFault&){break;}
    }
}
std::string_view WindowsServices::runtime_handler_name(RuntimeHandler handler) noexcept {
    if(!handler)return {};
#define X(name) if(handler==static_cast<RuntimeHandler>(&WindowsServices::name))return #name;
#include "runtime_route_names.inc"
#undef X
    return "未列名";
}
std::optional<std::uint32_t> WindowsServices::invoke_runtime(GuestState& state, GuestMemory& memory, const WindowsServiceDescriptor& service) {
    // 靜態初始化時會連續登錄大量解構。只讓共用 CRT 表直接進入，舊版 CRT 仍由各模組路由到自己的退出表。
    const auto register_exit=[&](const WindowsCall& call,std::string_view name)->std::uint64_t{
        const auto target=call(0);
        const bool quick=name.ends_with("quick_exit");
        auto& pending=quick?runtime_.quick_exit_callbacks:runtime_.exit_callbacks;
        // 每筆 8 位元組，保留原有的 32 MiB 防護上限。
        constexpr std::size_t limit=std::size_t{1}<<22;
        if(!target || pending.size()>=limit || runtime_.exiting)return name=="_onexit"?0:UINT32_MAX;
        memory.check(GuestAddress{target},1,Access::Execute);
        pending.push_back(target);
        static const bool trace=std::getenv("X64ARM_TRACE_CRT_EXIT")!=nullptr;
        if(trace)std::fprintf(stderr,"[crt_exit] pid=%u thread=%llu add=%#llx pending=%zu quick=%d\n",
            process_id(),static_cast<unsigned long long>(threads_.current),static_cast<unsigned long long>(target),pending.size(),quick);
        return name=="_onexit"?target:0;
    };
    if(service.family=="crt" && detail::exit_registration(service.symbol)){
        const WindowsCall call(state,memory,service);
        call.return_to(state,register_exit(call,service.symbol));
        return std::nullopt;
    }
    // 字元家族的操作已由不可變 descriptor 索引；完整與常駐入口共用 locale／ABI 實作。
    if(crt_character_requested() && crt_character_operation(service))return invoke_crt_character(state,memory,service);
    if(service.family=="user32.dll" || service.family=="gdi32.dll")gui_.message_threads.insert(threads_.current);
    using Handler=RuntimeHandler;
    // 處理函式由服務目錄宣告（群組＝路由單位），以 stub 對應的 descriptor 位置直接索引；
    // 內部組合呼叫傳入的臨時 descriptor 以家族＋名稱找到同一筆登錄。
    const auto& catalog=runtime_catalog();const std::span<const WindowsServiceDescriptor> table=catalog.table;
    const auto descriptor_address=reinterpret_cast<std::uintptr_t>(&service),descriptor_begin=reinterpret_cast<std::uintptr_t>(table.data());
    const auto cached=descriptor_address>=descriptor_begin && descriptor_address-descriptor_begin<table.size_bytes() && (descriptor_address-descriptor_begin)%sizeof(WindowsServiceDescriptor)==0;
    const auto entry=cached?(descriptor_address-descriptor_begin)/sizeof(WindowsServiceDescriptor):catalog.find(service.family,service.symbol);
    Handler handler{};bool format_service=false;
    static const bool format_provider=[] {const auto* setting=std::getenv("X64ARM_CRT_FORMAT_PROVIDER");return !setting || std::string_view(setting)!="0";}();
    if(entry<table.size()){handler=catalog.route(entry);format_service=catalog.format[entry]!=0;}
    else format_service=crt_format_symbol(service.symbol);
    if(handler){
        // uxtheme 的繪製（DrawThemeBackground 等）與緩衝繪製在 Windows 上不是可延後的 GDI 呼叫：返回時 DIB 已有內容，
        // 客體隨即直接讀像素（例如 Qt 的主題緩衝）。沿用不可延後 GDI 呼叫的前後 flush（只在 GUI 協調者執行，worker 不經過 uxtheme）。
        const bool gdi=(service.family=="gdi32.dll" || service.family=="msimg32.dll" || service.family=="uxtheme.dll" || handler==&WindowsServices::invoke_gdi) &&
            service.symbol!="GdiFlush" && service.symbol!="GdiGetBatchLimit" && service.symbol!="GdiSetBatchLimit";
        const bool batchable=gdi && begin_gdi_batch_call(memory,service);
        const auto result=(this->*handler)(state,memory,service);
        if(gdi)(void)end_gdi_batch_call(memory,batchable); // 隱式 flush 不改寫目前 API 的結果。
        return result;
    }
    if(const auto* owner=crt_output_format::retry_provider(service.family,service.symbol)){
        const auto base=crt_output_format::image_address(x86_);
        state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(std::string(owner->prefix)+std::string(service.symbol))};
        return std::nullopt;
    }
    if(x86_ && service.family=="msvcrtd.dll"){
        if(const auto entry_name=crt_output_format::debug_heap_entry(service.symbol);!entry_name.empty()){
            const auto base=crt_output_format::image_address(true);
            state.rip=GuestAddress{base+runtime_.builtin_images.at(base).export_names.at(std::string(entry_name))};
            return std::nullopt;
        }
    }
    const WindowsCall arg(state, memory, service);
    // 不可變 descriptor 已判定所屬 provider，格式化不再逐次穿過 TLS、heap 等家族。
    // 關閉開關仍走原分類順序，兩條路徑共用同一次 ABI 檢查與格式化本體。
    if(format_provider && format_service)return invoke_crt_format(state,memory,service,arg);
    const auto symbol = service.family=="msvcrtd.dll"?crt_output_format::debug_new_operation(service.symbol):service.symbol;
    std::uint64_t result = 0;
    const auto fail = [&](std::uint32_t error) { last_error_ = error; result = 0; };
    const auto heap_max_request=x86_?UINT64_C(0xffffffe0):UINT64_C(0xffffffffffffffe0);
    const auto retry_allocation=[&](std::uint64_t size){
        auto handler=runtime_.new_handler;
        auto mode=runtime_.new_mode;
        if(const auto* owner=crt_output_format::allocation_provider(service.family)){
            mode=static_cast<int>(memory.load(crt_output_format::allocation_cell(runtime_.builtin_images,x86_,*owner,true),32));
            handler=memory.load(crt_output_format::allocation_cell(runtime_.builtin_images,x86_,*owner,false),x86_?32:64);
        }
        if(mode && handler){
            start_callbacks(state,memory,{{handler,{size}}},Continuation::CrtNewRetry);return true;
        }
        memory.store(GuestAddress{runtime_.errno_cell},32,12);return false;
    };
    const auto tls_offset=[&](std::size_t index){return detail::tls_slot_offset(x86_,index);};
    const auto tls_slot = [&](std::size_t index) { return GuestAddress{(x86_?state.fs_base:state.gs_base)+tls_offset(index)}; };
    const auto clear_tls_slot = [&](std::size_t index) {
        runtime_.tls_values[index]=0;
        for(auto& [id,thread]:threads_.items) {
            (void)id;thread.tls_values[index]=0;
            // 退出物件可由 handle 保留，但其 TEB 已在切離執行緒後回收。
            if(thread.status!=ThreadStatus::Exited)
                memory.store(GuestAddress{thread.teb+tls_offset(index)},x86_?32:64,0);
        }
    };
    if(symbol=="FatalAppExitA" || symbol=="FatalAppExitW"){
        // 共用客體訊息框與程序結束流程，保留關閉對話框後才終止的順序。
        start_callbacks(state,memory,{
            {resolve("user32.dll",symbol.ends_with('W')?"MessageBoxW":"MessageBoxA").value,{0,arg(1),0,0x2010}},
            {resolve("kernel32.dll","ExitProcess").value,{0x40000015U}}
        },Continuation::Return,0);return std::nullopt;
    }else if (symbol == "LdrShutdownThread" || symbol == "LdrShutdownProcess" || symbol == "RtlProcessFlsData") {
        // 載入器的結束通知（RtlExitUserThread／RtlExitUserProcess 在終止前呼叫），與結束流程共用同一組回呼，持有載入鎖執行後回到呼叫者：
        // - RtlProcessFlsData(FlsData, Flags)：FlsData 是目前執行緒 TEB 的 FlsData（鏡像開啟時是鏡像位址，否則是 sync_fls_mirror 發布的
        //   每執行緒標記）時，旗標 1 執行並清除本執行緒的 FLS 回呼，旗標 2 釋放（FLS 值由引擎保存，清零即可）；NULL 或其他執行緒的資料不處理。
        // - LdrShutdownThread()：msvcp TSS 解構、FLS 回呼，主程式與已附加模組的 TLS 回呼和 DllMain(DLL_THREAD_DETACH)；之後本執行緒的
        //   結束流程不再重複執行緒通知（沿用 THREAD_CREATE_FLAGS_SKIP_THREAD_ATTACH 的旗標）。
        // - LdrShutdownProcess()：FLS 回呼、TLS 回呼與 DllMain(DLL_PROCESS_DETACH, lpReserved=1)，依載入順序反向，模組標成已分離。
        if (await_loader(state, memory)) return std::nullopt;
        std::vector<GuestCallback> callbacks;
        const auto drain_fls = [&] {
            for (std::size_t i = 0; i < runtime_.fls_used.size(); ++i) {
                if (runtime_.fls_used[i] && runtime_.fls_values[i] && runtime_.fls_callbacks[i]) callbacks.push_back({runtime_.fls_callbacks[i], {runtime_.fls_values[i]}});
                runtime_.fls_values[i] = 0;
            }
            sync_current_fls_mirror(memory);
        };
        if (symbol == "RtlProcessFlsData") {
            const auto teb = threads_.items.at(threads_.current).teb;
            const auto own = teb ? memory.load(GuestAddress{teb + (x86_ ? 0xfb4U : 0x17c8U)}, x86_ ? 32 : 64) : 0;
            if (arg(0) && arg(0) == own && (arg(1) & 3U)) {
                drain_fls();
                if (!(arg(1) & 1U)) callbacks.clear(); // 只釋放：不執行回呼
            }
        } else {
            msvcp_tss::append_destructors(x86_, runtime_, memory, callbacks);
            drain_fls();
            if (symbol == "LdrShutdownThread") {
                auto& thread = threads_.items.at(threads_.current);
                if (!thread.skip_thread_attach) {
                    for (const auto target : runtime_.image.tls_callbacks) callbacks.push_back({target, {runtime_.image.base, 3, 0}, true});
                    auto module_callbacks = module_thread_callbacks(3);
                    callbacks.insert(callbacks.end(), module_callbacks.begin(), module_callbacks.end());
                }
                thread.skip_thread_attach = true;
            } else {
                append_process_detach_callbacks(runtime_,callbacks);
            }
        }
        if (callbacks.empty()) result = 0;
        else { start_loader_callbacks(state, memory, std::move(callbacks), Continuation::Return, 0); return std::nullopt; }
    }else if (symbol == "FlsAlloc") {
        if (arg(0)) memory.check(GuestAddress{arg(0)}, 1, Access::Execute);
        result = UINT32_MAX;
        for (std::size_t i = 0; i < runtime_.fls_used.size(); ++i) if (!runtime_.fls_used[i]) {
            runtime_.fls_used[i] = true; runtime_.fls_values[i] = 0; runtime_.fls_callbacks[i] = arg(0);for(auto& [id,thread]:threads_.items){(void)id;thread.fls_values[i]=0;}for(auto& [handle,fiber]:threads_.fibers){(void)handle;fiber.fls_values[i]=0;} result = i; sync_fls_mirrors(memory); break;
        }
        if (result == UINT32_MAX) last_error_ = 8;
    } else if (symbol == "FlsGetValue" || symbol == "FlsGetValue2" || symbol == "FlsSetValue" || symbol == "FlsFree") {
        const auto index = static_cast<std::uint32_t>(arg(0));
        if (index >= runtime_.fls_used.size() || !runtime_.fls_used[index]) {if(symbol=="FlsGetValue2")result=0;else fail(87);}
        else if (symbol == "FlsGetValue" || symbol == "FlsGetValue2") { result = runtime_.fls_values[index]; if(symbol=="FlsGetValue")last_error_ = 0; }
        else if (symbol == "FlsSetValue") { runtime_.fls_values[index] = arg(1); result = 1; if(fls_mirror_)memory.store(GuestAddress{state.gs_base+0x1840+std::uint64_t{index}*8},64,arg(1));
            detail::fls_trace_record(threads_.current,index,arg(1)); }
        else {
            const auto callback = runtime_.fls_callbacks[index];std::vector<GuestCallback> callbacks;
            if (callback && runtime_.fls_values[index]) callbacks.push_back({callback,{runtime_.fls_values[index]}});
            for (auto& [id,thread] : threads_.items) {
                if (id!=threads_.current && thread.status!=ThreadStatus::Exited && callback && thread.fls_values[index]) callbacks.push_back({callback,{thread.fls_values[index]}});
                thread.fls_values[index]=0;
            }
            for(auto& [handle,fiber]:threads_.fibers){(void)handle;if(!fiber.active_thread && callback && fiber.fls_values[index])callbacks.push_back({callback,{fiber.fls_values[index]}});fiber.fls_values[index]=0;}
            runtime_.fls_values[index]=0;runtime_.fls_used[index]=false;runtime_.fls_callbacks[index]=0;sync_fls_mirrors(memory);
            if (!callbacks.empty()) {start_callbacks(state,memory,std::move(callbacks),Continuation::Return,1);return std::nullopt;}
            result=1;
        }
    } else if (symbol == "TlsAlloc") {
        result = UINT32_MAX;
        for (std::size_t i = 0; i < runtime_.tls_used.size(); ++i) if (!runtime_.tls_used[i]) { set_tls_allocation(memory,i,true);
            clear_tls_slot(i); result = i; break; }
        if (result == UINT32_MAX) last_error_ = 8;
    } else if (symbol == "TlsGetValue" || symbol == "TlsGetValue2" || symbol == "TlsSetValue" || symbol == "TlsFree") {
        const auto index = static_cast<std::uint32_t>(arg(0));
        const bool reading=symbol=="TlsGetValue" || symbol=="TlsGetValue2";
        // Windows TlsSetValue 對低 64 槽採最小驗證；Free 仍須是已配置槽。
        const bool valid=index<runtime_.tls_used.size() && (reading || (symbol=="TlsSetValue"?
            detail::tls_writable_index(index,runtime_.tls_used):runtime_.tls_used[index]));
        if (!valid) {if(symbol=="TlsGetValue2")result=0;else fail(87);}
        else if (reading) { if(symbol=="TlsGetValue")last_error_ = 0; result = runtime_.image.base ? memory.load(tls_slot(index), x86_?32:64) : runtime_.tls_values[index]; }
        else if (symbol == "TlsFree") { set_tls_allocation(memory,index,false); clear_tls_slot(index); result = 1; }
        else { runtime_.tls_values[index] = arg(1); if (runtime_.image.base) memory.store(tls_slot(index), x86_?32:64, arg(1)); result = 1; }
    } else if (symbol == "Sleep") { if (arg(0)) throw HostCallFault("單執行緒模式尚不支援等待其他執行緒的 Sleep"); }
    else if (symbol == "SetUnhandledExceptionFilter" || symbol=="__crtSetUnhandledExceptionFilter") { result = runtime_.unhandled_filter; runtime_.unhandled_filter = arg(0); }
    else if(symbol=="GetProcessUserModeExceptionPolicy"){
        if(!arg(0))last_error_=87;
        else try{memory.store(GuestAddress{arg(0)},32,runtime_.user_mode_exception_policy);result=1;}catch(const MemoryFault&){last_error_=998;}
    }else if(symbol=="SetProcessUserModeExceptionPolicy"){
        const auto flags_value=static_cast<std::uint32_t>(arg(0));
        if(flags_value&~1U)last_error_=87;else {runtime_.user_mode_exception_policy=flags_value;result=1;}
    }
    else if(symbol=="__crtGetShowWindowMode" || symbol=="_get_show_window_mode")result=runtime_.startup_show==UINT32_MAX?10U:runtime_.startup_show;
    else if(symbol=="_get_narrow_winmain_command_line" || symbol=="_get_wide_winmain_command_line") {
        const bool wide=symbol=="_get_wide_winmain_command_line";const unsigned unit=wide?2U:1U;
        const auto base=wide?command_line_address_.value:runtime_.command_ansi;
        std::uint64_t offset=0;bool quoted=false;
        // CRT WinMain 尾端保留原始引數文字，僅跳過第一個程式名稱與其後空白。
        for(;;offset+=unit){const auto ch=memory.load(GuestAddress{base+offset},static_cast<std::uint8_t>(unit*8));
            if(!ch || (!quoted && ch<=32))break;if(ch=='"')quoted=!quoted;
        }
        while(const auto ch=memory.load(GuestAddress{base+offset},static_cast<std::uint8_t>(unit*8))){if(ch>32)break;offset+=unit;}
        result=base+offset;
    }
    else if(symbol=="__crtTerminateProcess"){const auto code=static_cast<std::uint32_t>(arg(0));record_job_exit(code);return code;}
    else if(symbol=="_crt_debugger_hook" || symbol=="__crt_debugger_hook") {
        // CRT 的 debugger breakpoint 標記沒有預設副作用；保留 cdecl 參數與正常返回。
    }
    else if (symbol == "GetCommandLineA") result = runtime_.command_ansi;
    else if (symbol == "GetCurrentThreadId") result = thread_identifier(threads_.current);
    else if (symbol == "GetCurrentProcessId" || symbol=="_getpid") result = process_id();
    else if (symbol == "IsDBCSLeadByte") result = ansi_lead_byte(static_cast<std::uint8_t>(arg(0))); // UTF-8 ACP 沒有 DBCS lead byte
    else if (symbol == "GetACP") result = process_ansi_codepage();
    else if (symbol == "GetModuleHandleA" || symbol == "GetModuleHandleW") { if (arg(0)) fail(126); else result = runtime_.image.base; }
    else if (symbol == "GetStartupInfoA" || symbol == "GetStartupInfoW") {
        const auto size=x86_ ? 68U : 104U; memory.write(GuestAddress{arg(0)}, std::vector<std::uint8_t>(size)); memory.store(GuestAddress{arg(0)}, 32, size);
        if(runtime_.native_startup_window){
            const auto& window=*runtime_.native_startup_window;
            for(unsigned i=0;i<8;++i)memory.store(GuestAddress{arg(0)+(x86_?16U:32U)+i*4},32,window[i]);
            memory.store(GuestAddress{arg(0)+(x86_?48U:64U)},16,window[8]);
            const auto index=symbol.ends_with('W')?0U:2U;
            memory.store(GuestAddress{arg(0)+(x86_?8U:16U)},x86_?32:64,runtime_.native_startup_text[index]);
            memory.store(GuestAddress{arg(0)+(x86_?12U:24U)},x86_?32:64,runtime_.native_startup_text[index+1]);
            for(unsigned i=0;i<3;++i)memory.store(GuestAddress{arg(0)+(x86_?56U:80U)+i*(x86_?4U:8U)},x86_?32:64,runtime_.standard_handles[i]);
        }
        if(runtime_.startup_show!=UINT32_MAX){const auto flags=memory.load(GuestAddress{arg(0)+(x86_?44U:60U)},32);memory.store(GuestAddress{arg(0)+(x86_?44U:60U)},32,flags|1U);memory.store(GuestAddress{arg(0)+(x86_?48U:64U)},16,runtime_.startup_show);}
        if(runtime_.startup_handles){const auto flags=memory.load(GuestAddress{arg(0)+(x86_?44U:60U)},32);memory.store(GuestAddress{arg(0)+(x86_?44U:60U)},32,flags|0x100U);for(unsigned i=0;i<3;++i)memory.store(GuestAddress{arg(0)+(x86_?56U:80U)+i*(x86_?4U:8U)},x86_?32:64,(*runtime_.startup_handles)[i]);}
        if(runtime_.startup_reserved2_address){memory.store(GuestAddress{arg(0)+(x86_?50U:66U)},16,runtime_.startup_reserved2.size());memory.store(GuestAddress{arg(0)+(x86_?52U:72U)},x86_?32:64,runtime_.startup_reserved2_address);}
    } else if(const auto startup_cell=detail::crt_startup_cell_offset(symbol))result=runtime_base_.value+*startup_cell;
    else if (symbol == "_get_environ" || symbol == "_get_wenviron") {
        const auto cell = symbol == "_get_environ" ? runtime_.environ_cell : runtime_.wenviron_cell;
        const auto width = static_cast<std::uint8_t>(x86_ ? 32 : 64);
        memory.store(GuestAddress{arg(0)}, width, memory.load(GuestAddress{cell}, width));
    }
    else if(symbol=="_get_output_format" || symbol=="_set_output_format"){
        const auto cell=crt_output_format::flag_cell(runtime_.builtin_images,x86_,*crt_output_format::provider(service.family));
        const auto value=symbol=="_set_output_format"?static_cast<std::uint32_t>(arg(0)):0U;
        if(symbol=="_set_output_format" && value<=1)result=memory.atomic_rmw(cell,32,GuestMemory::AtomicRmw::Exchange,value);
        else {
            result=crt_output_format::load_flag(memory,cell);
            if(value>1){
                memory.store(GuestAddress{runtime_.errno_cell},32,22);
                if(!current_invalid_parameter_handler())return 0xc0000417U;
                start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::Return,result);
                return std::nullopt;
            }
        }
    }
    else if (symbol == "_get_printf_count_output" || symbol == "_set_printf_count_output") {
        const GuestAddress cell{runtime_base_.value+X64ARM_CRT_PRINTF_COUNT_OFFSET};
        result = memory.load(cell,32);
        if (symbol == "_set_printf_count_output") memory.store(cell,32,static_cast<std::uint32_t>(arg(0)) != 0);
    }
    else if (symbol == "_set_fmode" || symbol == "_get_fmode") {
        const bool setting=symbol=="_set_fmode";
        const auto mode=static_cast<std::uint32_t>(arg(0));
        if(setting?(mode!=0x4000 && mode!=0x8000 && mode!=0x10000):!arg(0)){
            memory.store(GuestAddress{runtime_.errno_cell},32,22);
            if(!current_invalid_parameter_handler())return 0xc0000417U;
            start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::Return,22);
            return std::nullopt;
        }
        if(setting)memory.store(GuestAddress{runtime_.fmode_cell},32,mode);
        else memory.store(GuestAddress{arg(0)},32,memory.load(GuestAddress{runtime_.fmode_cell},32));
    }
    else if (symbol == "_get_stream_buffer_pointers") {
        const auto stream=crt_stream(arg(0)),base=runtime_base_.value+0x800;
        const bool standard=stream>=base && stream<=base+256 && (stream-base)%128==0 && standard_open_[(stream-base)/128];
        if(!standard && !runtime_.streams.contains(stream)){memory.store(GuestAddress{runtime_.errno_cell},32,22);result=22;}
        else {
            // 回傳同一串流的客體 base／next／count 欄位，緩衝讀寫即時更新。
            auto& file=*crt_file(stream);import_crt_buffer(memory,file,x86_,base);crt_buffer_fields(memory,file);
            const auto fields=crt_field_address(file,x86_,base);const auto layout=crt_file_layout(x86_);
            const std::uint8_t width=x86_?32:64;const unsigned unit=width/8;
            for(unsigned i=1;i<4;++i)if(arg(i))memory.check(GuestAddress{arg(i)},unit,Access::Write);
            if(arg(1))memory.store(GuestAddress{arg(1)},width,fields+layout.base);
            if(arg(2))memory.store(GuestAddress{arg(2)},width,fields);
            if(arg(3))memory.store(GuestAddress{arg(3)},width,fields+layout.count);
        }
    }
    else if (symbol == "__p__fmode") result = runtime_.fmode_cell;
    else if (symbol == "__p__commode") result = runtime_.commode_cell;
    else if (symbol == "__p__adjust_fdiv") result = runtime_base_.value+72;
    else if (symbol == "_errno") result = runtime_.errno_cell;
    else if (symbol == "_configure_narrow_argv" || symbol == "_configure_wide_argv") {
        const auto mode=static_cast<std::uint32_t>(arg(0));
        if(mode>2){
            memory.store(GuestAddress{runtime_.errno_cell},32,22);
            if(const auto callback=current_invalid_parameter_handler()){
                start_callbacks(state,memory,{{callback,{0,0,0,0,0}}},Continuation::Return,22);
                return std::nullopt;
            }
            return UINT32_C(0xc0000409);
        }
        if(mode)result=configure_crt_argv(state,memory,symbol=="_configure_wide_argv",mode==2);
        if(result)memory.store(GuestAddress{runtime_.errno_cell},32,result);
    }
    else if (symbol == "_initialize_narrow_environment" || symbol == "_initialize_wide_environment" || symbol == "_get_initial_narrow_environment" || symbol == "_get_initial_wide_environment") {
        if(symbol=="_get_initial_narrow_environment"){
            const auto cell=runtime_.modules.contains("ucrtbase.dll")
                ? builtin_constant_address("ucrtbase.dll","__dcrt_initial_narrow_environment")
                : GuestAddress{runtime_base_.value+112};
            result=memory.load(cell,x86_?32:64);
        }
        else if(symbol=="_get_initial_wide_environment")result=memory.load(GuestAddress{runtime_base_.value+120},x86_?32:64);
    }
    else if (symbol == "_query_app_type") result = static_cast<std::uint32_t>(runtime_.app_type);
    else if (symbol == "_set_app_type") runtime_.app_type = static_cast<int>(arg(0));
    else if((crt_output_format::new_handler_service(symbol) || symbol==crt_output_format::new_handler_integer(x86_) ||
             symbol=="?set_new_handler@@YAP6AXXZP6AXXZ@Z") && crt_output_format::allocation_provider(service.family)){
        const auto* owner=crt_output_format::allocation_provider(service.family);
        const bool mode=symbol.ends_with("_new_mode");
        const auto cell=crt_output_format::allocation_cell(runtime_.builtin_images,x86_,*owner,mode);
        const auto bits=static_cast<std::uint8_t>(mode || x86_?32:64);
        if(symbol.starts_with("_query_"))result=memory.load(cell,bits);
        else if(symbol=="_callnewh"){
            if(const auto h=memory.load(cell,bits)){
                start_callbacks(state,memory,{{h,{arg(0)}}},Continuation::CrtNewResult);return std::nullopt;
            }
        }else if(mode && static_cast<std::uint32_t>(arg(0))>1){
            if(const auto h=current_invalid_parameter_handler()){
                start_callbacks(state,memory,{{h,{0,0,0,0,0}}},Continuation::CrtInvalidNewMode);return std::nullopt;
            }
            return UINT32_C(0xc0000409);
        }else{
            const auto next=(symbol=="_set_new_handler" || mode)?arg(0):0;
            result=memory.atomic_rmw(cell,bits,GuestMemory::AtomicRmw::Exchange,next);
            if(symbol=="?set_new_handler@@YAP6AXXZP6AXXZ@Z")result=0;
        }
    }
    else if (symbol == "_set_new_handler") {result=runtime_.new_handler;runtime_.new_handler=arg(0);}
    else if (symbol == "_query_new_handler") result=runtime_.new_handler;
    else if (symbol == "_query_new_mode") result=static_cast<std::uint32_t>(runtime_.new_mode);
    else if (symbol == "_callnewh") {
        if(runtime_.new_handler){start_callbacks(state,memory,{{runtime_.new_handler,{arg(0)}}},Continuation::CrtNewResult);return std::nullopt;}
    }
    else if (symbol == "_set_new_mode") {
        const auto mode=static_cast<std::uint32_t>(arg(0));
        if(mode>1){
            if(current_invalid_parameter_handler()){start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::CrtInvalidNewMode);return std::nullopt;}
            return UINT32_C(0xc0000409);
        }
        result=static_cast<std::uint32_t>(runtime_.new_mode);runtime_.new_mode=static_cast<int>(mode);
    }
    else if (symbol == "_configthreadlocale") { result = static_cast<std::uint32_t>(runtime_.thread_locale); if (arg(0)) runtime_.thread_locale = static_cast<int>(arg(0)); }
    else if (symbol == "__setusermatherr") { result = runtime_.math_handler; runtime_.math_handler = arg(0); }
    else if(symbol=="_set_thread_local_invalid_parameter_handler") {auto& thread=threads_.items.at(threads_.current);result=thread.invalid_parameter_handler;thread.invalid_parameter_handler=arg(0);}
    else if(symbol=="_abs64" || symbol=="llabs" || symbol=="imaxabs"){
        const auto value=arg(0);
        arg.return_to(state,(value>>63)?0-value:value,true);
        return std::nullopt;
    }
    // 使用無號減法，最小有號值維持其原有的位元表示。
    else if(symbol=="abs" || symbol=="labs"){
        const auto value=static_cast<std::uint32_t>(arg(0));
        result=(value>>31)?0U-value:value;
    }
    else if(symbol=="_rotl" || symbol=="_lrotl")result=std::rotl(static_cast<std::uint32_t>(arg(0)),static_cast<std::int32_t>(arg(1)));
    else if(symbol=="_rotr" || symbol=="_lrotr")result=std::rotr(static_cast<std::uint32_t>(arg(0)),static_cast<std::int32_t>(arg(1)));
    else if(symbol=="_rotl64" || symbol=="_rotr64"){
        const auto value=arg(0);
        const auto count=static_cast<std::int32_t>(arg(1));
        arg.return_to(state,symbol=="_rotl64"?std::rotl(value,count):std::rotr(value,count),true);
        return std::nullopt;
    }
    else if(symbol=="_byteswap_ushort")result=__builtin_bswap16(static_cast<std::uint16_t>(arg(0)));
    else if(symbol=="_byteswap_ulong")result=__builtin_bswap32(static_cast<std::uint32_t>(arg(0)));
    else if(symbol=="_byteswap_uint64") {
        const auto value=x86_?memory.load(GuestAddress{state.reg(Gpr::Rsp)+4},64):arg(0);
        result=__builtin_bswap64(value);
        if(x86_)state.reg(Gpr::Rdx)=static_cast<std::uint32_t>(result>>32);
    }
    else if(symbol=="_msize" && guest_heap_contains(arg(0)))result=guest_heap_block_size(memory,arg(0));
    else if(symbol=="_msize") {const auto found=allocations_.find(arg(0));if(found!=allocations_.end())result=found->second;else {memory.store(GuestAddress{runtime_.errno_cell},32,22);result=UINT64_MAX;}}
    else if (symbol == "_set_invalid_parameter_handler") { result = runtime_.invalid_parameter_handler; runtime_.invalid_parameter_handler = arg(0); }
    else if (symbol == "_initterm" || symbol == "_initterm_e") {
        const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        const auto begin=arg(0),end=arg(1);
        if(end<begin || (end-begin)%unit || end-begin>memory.limit())throw HostCallFault("CRT initializer table 不合法");
        // 客體表格受記憶體預算約束；宿主僅保留目前一個 callback，不限制合法表格的筆數。
        for(auto at=begin;at<end;at+=unit){
            const auto target=memory.load(GuestAddress{at},bits);
            if(!target)continue;
            start_callbacks(state,memory,{{target,{}}},symbol=="_initterm_e"?Continuation::InitTermE:Continuation::InitTerm);
            auto& frame=runtime_.callbacks.back();frame.initializer_next=at+unit;frame.initializer_end=end;
            return std::nullopt;
        }
    } else if(symbol=="_initialize_onexit_table" || symbol=="_register_onexit_function" || symbol=="_execute_onexit_table") {
        const unsigned width=x86_?32:64,unit=width/8;const auto onexit_table=arg(0);
        if(!onexit_table)result=UINT32_MAX;
        else {
            crt_exit::Table exits{memory,GuestAddress{onexit_table},x86_};
            if(symbol=="_register_onexit_function"){
                const bool added=exits.append(arg(1),[&](auto size){return allocate_heap(memory,size);},[&](auto old){
                    if(allocations_.contains(old) || guest_heap_contains(old))(void)free_heap(memory,old,state);
                });
                if(!added)result=UINT32_MAX;
            } else if(symbol=="_execute_onexit_table"){
                const auto begin=exits.begin;
                auto end=exits.end;
                while(end>begin){
                    end-=unit;const auto callback=memory.load(GuestAddress{end},static_cast<std::uint8_t>(width));memory.store(GuestAddress{onexit_table+unit},static_cast<std::uint8_t>(width),end);
                    if(callback){start_callbacks(state,memory,{{callback,{}}},Continuation::OnExitTable);return std::nullopt;}
                }
                if(begin && (allocations_.contains(begin) || guest_heap_contains(begin)))(void)free_heap(memory,begin,state);
                memory.write(GuestAddress{onexit_table},std::vector<std::uint8_t>(unit*3));
            }
        }
    } else if(symbol=="__dllonexit") {
        const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);
        if(!arg(1) || !arg(2)){arg.return_to(state,0);return std::nullopt;}
        memory.check(GuestAddress{arg(1)},unit,Access::Write);memory.check(GuestAddress{arg(2)},unit,Access::Write);
        const auto begin=memory.load(GuestAddress{arg(1)},bits),end=memory.load(GuestAddress{arg(2)},bits);
        if(!arg(0) || !begin || !end || end<begin || (end-begin)%unit || memory.limit()<unit || end-begin>memory.limit()-unit)result=0;
        else {
            // VC 的 DLL 啟動程式可先 EncodePointer；此 API 只保存指標，呼叫方在退出時解碼並呼叫。
            // 不將不透明值作 Execute 檢查，也不在此處解碼或執行。
            std::vector<std::uint8_t> bytes(static_cast<std::size_t>(end-begin+unit));
            if(end!=begin)memory.read(GuestAddress{begin},std::span(bytes).first(bytes.size()-unit));
            const auto target=allocate_heap(memory,bytes.size());
            if(target){memory.write(GuestAddress{target},bytes);memory.store(GuestAddress{target+end-begin},bits,arg(0));
                if(begin && (allocations_.contains(begin) || guest_heap_contains(begin)))(void)free_heap(memory,begin,state);
                memory.store(GuestAddress{arg(1)},bits,target);memory.store(GuestAddress{arg(2)},bits,target+bytes.size());result=arg(0);
            }
        }
    } else if (symbol == "_c_exit")result=0; // 快速清理保留待執行的退出回呼與尚未送出的資料。
    else if(detail::exit_registration(symbol)){
        result=register_exit(arg,symbol);
    } else if(symbol=="_register_thread_local_exe_atexit_callback") {
        if(runtime_.tls_exit_callback)return 3;
        if(arg(0))memory.check(GuestAddress{arg(0)},1,Access::Execute);
        runtime_.tls_exit_callback=arg(0);
    } else if (symbol == "exit" || symbol == "_cexit" || symbol=="quick_exit") {
        const bool quick=symbol=="quick_exit";
        const auto value = symbol != "_cexit" ? (UINT64_C(1) << 32) | (quick?UINT64_C(1)<<33:0) | static_cast<std::uint32_t>(arg(0)) : 0;
        auto& pending=quick?runtime_.quick_exit_callbacks:runtime_.exit_callbacks;
        std::vector<GuestCallback> callbacks;
        // UCRT 的主執行緒 TLS 解構先於一般 atexit，快速 _exit 不走此路徑。
        if(!quick && runtime_.tls_exit_callback){callbacks.push_back({runtime_.tls_exit_callback,{0,0,0}});runtime_.tls_exit_callback=0;}
        else if (!pending.empty()) { callbacks.push_back({pending.back(), {}}); pending.pop_back(); }
        start_callbacks(state, memory, std::move(callbacks), Continuation::CrtExit, value); return std::nullopt;
    } else if (symbol == "_exit") return finish_process(state, memory, static_cast<std::uint32_t>(arg(0)));
    else if (symbol == "_set_abort_behavior") {result=runtime_.crt_abort_behavior;runtime_.crt_abort_behavior=(runtime_.crt_abort_behavior&~static_cast<std::uint32_t>(arg(1)))|(static_cast<std::uint32_t>(arg(0))&static_cast<std::uint32_t>(arg(1)));}
    else if (symbol == "abort") {
        report_crt_fast_fail(state,memory,symbol);
        if(runtime_.crt_abort_behavior&1U){constexpr std::string_view message="This application has requested the Runtime to terminate it in an unusual way.\n";(void)write_standard_output(2,{reinterpret_cast<const std::uint8_t*>(message.data()),message.size()});}
        const auto abort_callback=runtime_.signals[22];
        if(abort_callback>1){runtime_.signals[22]=0;start_callbacks(state,memory,{{abort_callback,{22}}},Continuation::Exit,3);return std::nullopt;}
        return 3;
    }
    else if (symbol == "_aligned_msize") {
        // UCRT：pointer 必須是 _aligned_* 的起始地址，alignment／offset 與配置時相同。
        const auto found = runtime_.aligned_allocations.find(arg(0));
        std::optional<AlignedAllocation> allocation;
        if(guest_heap_contains(arg(0)))allocation=guest_heap_aligned_allocation(memory,arg(0));
        else if(found!=runtime_.aligned_allocations.end())allocation=found->second;
        if (!arg(0) || !allocation || arg(1) != allocation->alignment || arg(2) != allocation->offset) {
            memory.store(GuestAddress{runtime_.errno_cell}, 32, 22);
            if (current_invalid_parameter_handler()) {start_callbacks(state, memory, {{current_invalid_parameter_handler(), {0,0,0,0,0}}}, Continuation::Return, x86_?UINT32_MAX:UINT64_MAX);return std::nullopt;}
            return UINT32_C(0xc0000409);
        }
        result = allocation->size;
    }
    else if (symbol == "_aligned_malloc" || symbol == "_aligned_realloc" || symbol == "_aligned_free" || symbol == "_aligned_offset_malloc" ||
             symbol == "_aligned_offset_realloc" || symbol == "_aligned_recalloc" || symbol == "_aligned_offset_recalloc") {
        std::optional<std::uint64_t> failed_request;
        const bool reallocating = symbol.ends_with("realloc") || symbol.ends_with("recalloc");
        const bool clearing = symbol.ends_with("recalloc"), offsetting = symbol.starts_with("_aligned_offset_");
        const auto pointer = reallocating || symbol == "_aligned_free" ? arg(0) : 0;
        const auto found = runtime_.aligned_allocations.find(pointer);
        std::optional<AlignedAllocation> previous_allocation;
        if(guest_heap_contains(pointer))previous_allocation=guest_heap_aligned_allocation(memory,pointer);
        else if(found!=runtime_.aligned_allocations.end())previous_allocation=found->second;
        const auto release = [&](std::uint64_t address) {
            if (!address) return;
            if(guest_heap_contains(address)){
                guest_heap_free(memory,guest_heap_aligned_allocation(memory,address).base);return;
            }
            const auto allocation = runtime_.aligned_allocations.find(address);
            if (allocation == runtime_.aligned_allocations.end()) throw HostCallFault("_aligned_free 收到非對齊配置起始地址");
            if (!free_heap(memory, allocation->second.base, state)) throw HostCallFault("對齊配置的底層 heap block 已失效");
            runtime_.aligned_allocations.erase(allocation);
        };
        if (symbol == "_aligned_free") release(pointer);
        else {
            // recalloc 的元素數×大小溢位依 UCRT 回報 ENOMEM。
            const auto count = clearing ? arg(1) : 1, unit = clearing ? arg(2) : arg(reallocating ? 1 : 0);
            const bool overflow = clearing && unit && count > heap_max_request / unit;
            const auto size = overflow ? 0 : count * unit, alignment = arg(clearing ? 3 : reallocating ? 2 : 1);
            const auto offset = offsetting ? arg(clearing ? 4 : reallocating ? 3 : 2) : 0;
            if (pointer && !previous_allocation) throw HostCallFault("_aligned_realloc 不可接收 malloc 配置或非起始地址");
            if (overflow) memory.store(GuestAddress{runtime_.errno_cell}, 32, 12); // 保留原配置，回傳 NULL。
            else if (pointer && !size) release(pointer); // UCRT 先處理 size=0，再檢查 alignment。
            // _aligned_malloc／_aligned_offset_malloc 的 size=0 合法（CRT 只驗證 alignment 為 2 的冪次及 offset==0 或 offset<size），
            // 回傳可釋放的唯一指標；配置流程至少保留一個 payload byte。
            else if (!alignment || (alignment & (alignment - 1)) || (offset && offset >= size) || (pointer && (alignment != previous_allocation->alignment || offset != previous_allocation->offset))) {
                memory.store(GuestAddress{runtime_.errno_cell}, 32, 22);
                if (current_invalid_parameter_handler()) {
                    start_callbacks(state, memory, {{current_invalid_parameter_handler(), {0,0,0,0,0}}}, Continuation::Return);
                    return std::nullopt;
                }
                // UCRT 預設 _invoke_watson 使用 FAST_FAIL_INVALID_ARG。
                // 直接終止客體；不得執行 CRT/FLS/TLS 清理或派送可攔截的 SEH/VEH。
                return UINT32_C(0xc0000409);
            } else if (pointer && size <= previous_allocation->size) {
                if(guest_heap_contains(pointer))memory.store(GuestAddress{pointer-guest_heap_aligned_header},64,size);
                else found->second.size = size;
                result = pointer;
            } else {
                const auto allocate = [&](std::uint64_t requested) -> std::uint64_t {
                    // 與原生常式共享標頭，保存原始大小及對齊／前置位移，供 msize／realloc／recalloc 使用。
                    // 額外保留至少一個 payload byte，避免 size=0 的回傳值落到下一區塊。
                    const auto max_aligned=guest_heap_aligned_limit();
                    const auto effective_aligned=std::max<std::uint64_t>(guest_heap_aligned_header,alignment);
                    const auto payload=std::max(UINT64_C(1),requested);
                    if(!offset && alignment<=max_aligned && requested<=guest_heap_request_limit() &&
                       payload+effective_aligned<=guest_heap_request_limit()+guest_heap_aligned_header){
                        const auto base=guest_heap_allocate(memory,payload+effective_aligned);
                        if(base){
                            const auto address=(base+guest_heap_aligned_header+effective_aligned-1)&~(effective_aligned-1);
                            const auto extra=address-base-guest_heap_aligned_header;
                            try{
                                memory.store(GuestAddress{address-guest_heap_aligned_header},64,requested);
                                memory.store(GuestAddress{address-8},64,(extra<<32)|alignment);
                            }catch(...){guest_heap_free(memory,base);throw;}
                            return address;
                        }
                    }
                    // 至少保留一個 pointer header，使回傳值與 malloc 的 base 必定不同。
                    // 對齊值 1/2/4 仍具有 pointer 自然對齊。
                    const auto header=x86_?UINT64_C(4):UINT64_C(8);
                    const auto effective = std::max(header, alignment);
                    const auto overhead = effective - 1 + header;
                    if (overhead > heap_max_request || requested > heap_max_request - overhead) {
                        memory.store(GuestAddress{runtime_.errno_cell}, 32, 12); return 0;
                    }
                    const auto base = allocate_heap(memory, requested + overhead);
                    if (!base) { failed_request=requested+overhead; return 0; }
                    // (address+offset) 對齊；offset 小於配置大小，位移仍落在保留的 overhead 內。
                    const auto address = ((base + header + offset + effective - 1) & ~(effective - 1)) - offset;
                    try {
                        memory.store(GuestAddress{address - header}, x86_?32:64, base);
                        runtime_.aligned_allocations.emplace(address, AlignedAllocation{base, requested, alignment, offset});
                    } catch (const std::bad_alloc&) {
                        (void)free_heap(memory, base, state);
                        memory.store(GuestAddress{runtime_.errno_cell}, 32, 12); return 0;
                    } catch (...) { (void)free_heap(memory, base, state); throw; }
                    return address;
                };
                std::vector<std::uint8_t> previous;
                try {
                    if (pointer) {
                        previous.resize(static_cast<std::size_t>(std::min(size, previous_allocation->size)));
                        memory.read(GuestAddress{pointer}, previous);
                    }
                } catch (const std::bad_alloc&) { memory.store(GuestAddress{runtime_.errno_cell}, 32, 12); }
                if (!pointer || previous.size() == std::min(size, previous_allocation->size)) {
                    result = allocate(size);
                    if (result && pointer) {
                        try { memory.write(GuestAddress{result}, previous); release(pointer); }
                        catch (...) { release(result); throw; }
                    }
                    // _aligned_recalloc：新擴充的部分清為零。
                    if (result && clearing && size > previous.size()) memory.write(GuestAddress{result + previous.size()}, std::vector<std::uint8_t>(static_cast<std::size_t>(size - previous.size())));
                }
            }
        }
        if(!result && failed_request && retry_allocation(*failed_request))return std::nullopt;
    }
    else if (symbol == "malloc" || symbol == "calloc") {
        const auto count=arg(0),unit=symbol=="calloc"?arg(1):1;
        if(unit && count>heap_max_request/unit)memory.store(GuestAddress{runtime_.errno_cell},32,12);
        else {
            const auto size=count*unit;result=guest_heap_allocate(memory,size);
            if(result){if(symbol=="calloc")memory.write(GuestAddress{result},std::vector<std::uint8_t>(static_cast<std::size_t>(std::max<std::uint64_t>(size,1)),0));}
            else result=allocate_heap(memory,size);
            if(!result && retry_allocation(size))return std::nullopt;
        }
    } else if (symbol == "free") { if (!free_heap(memory, arg(0), state)) throw HostCallFault("free 收到非配置起始地址"); }
    else if (symbol == "realloc" && guest_heap_contains(arg(0))) {
        // 配置區區塊：縮小或同級距原地保留；放大時配置新區塊、複製舊區塊內容後釋放。
        const auto old_size=guest_heap_block_size(memory,arg(0));
        if(!arg(1)){guest_heap_free(memory,arg(0));}
        else if(arg(1)>heap_max_request)memory.store(GuestAddress{runtime_.errno_cell},32,12);
        else if(arg(1)<=old_size)result=arg(0);
        else {
            result=guest_heap_allocate(memory,arg(1));if(!result)result=allocate_heap(memory,arg(1));
            if(!result && retry_allocation(arg(1)))return std::nullopt;
            if(result){std::vector<std::uint8_t> bytes(static_cast<std::size_t>(old_size));memory.read(GuestAddress{arg(0)},bytes);
                memory.write(GuestAddress{result},bytes);guest_heap_free(memory,arg(0));}
        }
    }
    else if (symbol == "realloc") {
        const auto found = allocations_.find(arg(0));
        if(arg(0) && found==allocations_.end())throw HostCallFault("realloc 收到非配置起始地址");
        if(arg(0) && !arg(1))(void)free_heap(memory,arg(0),state);
        else if(arg(1)>heap_max_request)memory.store(GuestAddress{runtime_.errno_cell},32,12);
        else {
            // realloc(NULL, n) 等同 malloc(n)：同樣先取配置區的級距區塊（原本一律落在一般 heap，之後的 free／realloc 都只能由協調者處理）。
            if(arg(0))result=reallocate_heap(memory,arg(0),arg(1),state);
            else{result=guest_heap_allocate(memory,arg(1));if(!result)result=allocate_heap(memory,arg(1));}
            if(!result && retry_allocation(arg(1)))return std::nullopt;
        }
    } else if (symbol == "_recalloc") {
        // MSVC：以 count×size 重新配置；乘積溢位為 ENOMEM，NULL 視同 calloc，大小 0 釋放，擴增部分清零。
        const auto found = allocations_.find(arg(0));
        const bool guest=guest_heap_contains(arg(0));
        if(arg(0) && !guest && found==allocations_.end())throw HostCallFault("_recalloc 收到非配置起始地址");
        const auto count=arg(1),unit=arg(2);
        if(unit && count>heap_max_request/unit)memory.store(GuestAddress{runtime_.errno_cell},32,12);
        else {
            const std::uint64_t size=count*unit,previous=arg(0)?(guest?guest_heap_block_size(memory,arg(0)):found->second):0;
            if(arg(0) && !size)(void)free_heap(memory,arg(0),state);
            else {
                if(guest){
                    result=size<=previous?arg(0):guest_heap_allocate(memory,size);
                    if(!result)result=allocate_heap(memory,size);
                    if(result && result!=arg(0)){
                        memory.move(GuestAddress{result},GuestAddress{arg(0)},static_cast<std::size_t>(previous));
                        guest_heap_free(memory,arg(0));
                    }
                }else result=arg(0)?reallocate_heap(memory,arg(0),size,state):allocate_heap(memory,size);
                if(!result && retry_allocation(size))return std::nullopt;
                if(result && size>previous)memory.fill(GuestAddress{result+previous},0,static_cast<std::size_t>(size-previous));
            }
        }
    } else if (symbol == "RtlMoveMemory" || symbol == "memcpy" || symbol == "memmove" || symbol == "memset" || symbol == "memcmp") {
        const auto count = arg(2); if (count > memory.limit()) throw HostCallFault("CRT memory operation 超過上限");
        if (symbol == "memcmp") {
            result=static_cast<std::uint32_t>(memory.compare(GuestAddress{arg(0)},GuestAddress{arg(1)},static_cast<std::size_t>(count)));
        } else {
            if(symbol=="memset")memory.fill(GuestAddress{arg(0)},static_cast<std::uint8_t>(arg(1)),static_cast<std::size_t>(count));
            else move_crt_range(memory,arg(0),arg(1),static_cast<std::size_t>(count));
            result=arg(0);
        }
    } else if (symbol == "strstr" || symbol == "strchr" || symbol == "strrchr") {
        const auto text = read_ansi(memory, arg(0));
        const auto position = symbol == "strstr" ? text.find(read_ansi(memory, arg(1))) : (arg(1) & 255) == 0 ? text.size() :
            symbol == "strchr" ? text.find(static_cast<char>(arg(1) & 255)) : text.rfind(static_cast<char>(arg(1) & 255));
        result = position == std::string::npos ? 0 : arg(0) + position;
    }
    else if (symbol == "strlen") result = ansi_length(memory, arg(0));
    else if (symbol == "strcmp" || symbol == "strncmp") {
        const auto count = symbol == "strncmp" ? arg(2) : UINT64_C(1048576);
        if (count > 1048576) throw HostCallFault("CRT 字串比較超過上限");
        if(count){
            // 首字元即可決定的短呼叫留在入口，避免額外進入批次核心。
            const auto a=memory.load(GuestAddress{arg(0)},8),b=memory.load(GuestAddress{arg(1)},8);
            if(a!=b)result=static_cast<std::uint32_t>(static_cast<int>(a)-static_cast<int>(b));
            else if(a && count>1)result=static_cast<std::uint32_t>(compare_ansi(memory,arg(0)+1,arg(1)+1,static_cast<std::size_t>(count-1)));
        }
    } else if (symbol=="strcat" || symbol=="strncat" || symbol=="wcscat" || symbol=="wcsncat") {
        const bool wide=symbol.starts_with("w"),bounded=symbol=="strncat" || symbol=="wcsncat";
        const auto stride=wide?2U:1U;const auto count=bounded?arg(2):UINT64_C(1048576);
        if(count>1048576)throw HostCallFault("CRT 字串串接超過上限");
        const auto address=[&](std::uint64_t base,std::uint64_t index) {
            if(index>(UINT64_MAX-base)/stride)throw HostCallFault("CRT 字串串接地址溢位");
            return GuestAddress{base+index*stride};
        };
        std::uint64_t length=0;
        while(memory.load(address(arg(0),length),static_cast<std::uint8_t>(stride*8))) {
            if(++length>=1048576)throw HostCallFault("CRT 目的字串沒有上限內的 NUL");
        }
        std::vector<std::uint8_t> tail;bool terminated=false;
        for(std::uint64_t i=0;i<count;++i) {
            const auto value=memory.load(address(arg(1),i),static_cast<std::uint8_t>(stride*8));
            if(!value){terminated=true;break;}
            tail.push_back(static_cast<std::uint8_t>(value));if(wide)tail.push_back(static_cast<std::uint8_t>(value>>8));
        }
        if(!bounded && !terminated)throw HostCallFault("CRT 來源字串沒有上限內的 NUL");
        tail.resize(tail.size()+stride);memory.write(address(arg(0),length),tail);result=arg(0);
    } else if (symbol == "strcpy" || symbol == "strncpy") {
        const bool bounded=symbol=="strncpy";
        if(detail::copy_crt_string(memory,arg(0),arg(1),false,bounded,bounded?arg(2):0,state.reg(Gpr::Rsp),x86_?4:8)){
            arg.return_to(state,arg(0));return std::nullopt;
        }
        std::vector<std::uint8_t> bytes;
        if (symbol == "strcpy") bytes = bytes_of(read_ansi(memory, arg(1)));
        else {
            if (arg(2) > 1048576 || arg(2) > UINT64_MAX - arg(1)) throw HostCallFault("strncpy 範圍超過上限");
            bytes.resize(static_cast<std::size_t>(arg(2)), 0);
            for (std::size_t i = 0; i < bytes.size(); ++i) {
                const auto value = static_cast<std::uint8_t>(memory.load(GuestAddress{arg(1) + i}, 8));
                if (!value) break;
                bytes[i] = value;
            }
        }
        memory.write(GuestAddress{arg(0)}, bytes); result = arg(0);
    } else if (symbol == "__acrt_iob_func" || symbol == "__iob_func") {
        const auto index = symbol == "__iob_func" ? 0 : arg(0);
        if (index > 2) throw HostCallFault("CRT 標準串流索引不合法"); result = runtime_base_.value + 0x800 + index * 0x80;
    } else if (symbol == "fflush") result = 0;
    else if (symbol == "setvbuf") { if (crt_stream(arg(0)) < runtime_base_.value + 0x800 || crt_stream(arg(0)) > runtime_base_.value + 0x900) result = UINT32_MAX; }
    else if(symbol=="puts" || symbol=="putchar")return invoke_crt_runtime_extra(state,memory,service);
    else if(symbol=="_invoke_watson"){report_crt_fast_fail(state,memory,symbol);return 0xc0000409U;}
    else if(symbol=="_invalid_parameter_noinfo" || symbol=="_invalid_parameter" || symbol=="_invalid_parameter_noinfo_noreturn"){
        if(!current_invalid_parameter_handler() || symbol=="_invalid_parameter_noinfo_noreturn")report_crt_fast_fail(state,memory,symbol);
        if(current_invalid_parameter_handler()){
            std::vector<std::uint64_t> values(5,0);if(symbol=="_invalid_parameter")for(unsigned i=0;i<5;++i)values[i]=arg(i);
            const bool fatal=symbol=="_invalid_parameter_noinfo_noreturn";
            start_callbacks(state,memory,{{current_invalid_parameter_handler(),std::move(values)}},fatal?Continuation::Exit:Continuation::Return,fatal?0xc0000409U:0);return std::nullopt;
        }
        return 0xc0000409U;
    }
    else if(crt_format_symbol(symbol))return invoke_crt_format(state,memory,service,arg);
    else if (symbol == "signal" || symbol=="raise") {
        const auto signal=static_cast<std::uint32_t>(arg(0));
        if(signal!=2 && signal!=4 && signal!=8 && signal!=11 && signal!=15 && signal!=21 && signal!=22){
            memory.store(GuestAddress{runtime_.errno_cell},32,22);
            if(const auto invalid_callback=current_invalid_parameter_handler()){start_callbacks(state,memory,{{invalid_callback,{0,0,0,0,0}}},Continuation::Return,UINT32_MAX);return std::nullopt;}
            return 0xc0000409U;
        }
        auto& signal_callback=runtime_.signals[signal];
        if(symbol=="signal"){result=signal_callback;signal_callback=arg(1);}
        else if(signal_callback!=1){
            if(!signal_callback){if(signal!=15)return 3;}
            else {const auto callback=signal_callback;signal_callback=0;start_callbacks(state,memory,{{callback,signal==8?std::vector<std::uint64_t>{signal,0x8c}:std::vector<std::uint64_t>{signal}}},Continuation::Return,0);return std::nullopt;}
        }
    }
    else if (symbol == "__getmainargs" || symbol == "__wgetmainargs" || symbol=="__GetMainArgs") {
        const unsigned unit=x86_?4U:8U;const auto bits=static_cast<std::uint8_t>(unit*8);const bool wide=symbol=="__wgetmainargs";
        memory.check(GuestAddress{arg(0)}, 4, Access::Write); memory.check(GuestAddress{arg(1)}, unit, Access::Write); memory.check(GuestAddress{arg(2)}, unit, Access::Write);
        if(configure_crt_argv(state,memory,wide,static_cast<std::uint32_t>(arg(3))!=0))
            (void)configure_crt_argv(state,memory,wide,false);
        memory.store(GuestAddress{arg(0)}, 32, memory.load(GuestAddress{runtime_.argc_cell}, 32));
        memory.store(GuestAddress{arg(1)}, bits, memory.load(GuestAddress{wide?runtime_.wargv_cell:runtime_.argv_cell}, bits));
        memory.store(GuestAddress{arg(2)}, bits, memory.load(GuestAddress{wide?runtime_.wenviron_cell:runtime_.environ_cell}, bits));
        // CRTDLL 固定傳入 new mode 0，MSVCRT20 則直接傳 int。後續版本才接收可省略的 int 指標。
        std::optional<std::uint32_t> mode;
        if(symbol=="__GetMainArgs")mode=0;
        else if(service.family=="msvcrt20.dll")mode=static_cast<std::uint32_t>(arg(4));
        else if(arg(4))mode=static_cast<std::uint32_t>(memory.load(GuestAddress{arg(4)},32));
        if(mode){
            if(*mode>1){
                memory.store(GuestAddress{runtime_.errno_cell},32,22);
                if(const auto callback=current_invalid_parameter_handler()){
                    start_callbacks(state,memory,{{callback,{0,0,0,0,0}}},Continuation::Return,0);
                    return std::nullopt;
                }
                return UINT32_C(0xc0000409);
            }
            if(const auto* startup_owner=crt_output_format::allocation_provider(service.family))
                memory.atomic_rmw(crt_output_format::allocation_cell(runtime_.builtin_images,x86_,*startup_owner,true),32,GuestMemory::AtomicRmw::Exchange,*mode);
            else runtime_.new_mode=static_cast<int>(*mode);
        }
    } else throw HostCallFault("尚未實作此執行階段服務：" + std::string(symbol));
    arg.return_to(state, result); return std::nullopt;
}
#ifdef X64ARM_HOST_SERVICES_PARALLEL_SERVICE
bool WindowsServices::parallel_crt_format_service(GuestAddress address)const noexcept {
    static const bool enabled=[] {const auto* value=std::getenv("X64ARM_AOT_WORKER_CRT_FORMAT");return !value || std::string_view(value)!="0";}();
    if(!enabled || x86_)return false;
    const auto* descriptor=detail::runtime_stub_descriptor(stub_base_,address);
    if(!descriptor || (descriptor->family!="crt" && !crt_output_format::provider(descriptor->family)) || !crt_format_symbol(descriptor->symbol))return false;
    const auto layout=crt_format_layout(*descriptor);
    return !layout.stream && !layout.console;
}
bool WindowsServices::invoke_parallel_crt_format(GuestState& state,GuestMemory& memory,std::uint64_t tid){
    // 呼叫者已持有共用映射鎖並核對 context 身分；locale 表與 CRT 待完成作業
    // 由協調者在獨占鎖／全停時修改。worker 不借用 threads_.current。
    const auto pending=runtime_.crt_io_operations.find(tid);
    if(pending!=runtime_.crt_io_operations.end() && std::any_of(pending->second.begin(),pending->second.end(),
        [](const auto& operation){return operation.id!=0;}))return false;
    const auto* descriptor=detail::runtime_stub_descriptor(stub_base_,state.rip);
    if(!descriptor)return false;
    struct Chunk {std::uint8_t* data;std::size_t size;};std::vector<Chunk> chunks;
    std::vector<std::uint8_t> bytes;std::uint64_t result=0;std::optional<WindowsCall> call;
    try {
        call.emplace(state,memory,*descriptor);const auto& arg=*call;const auto layout=crt_format_layout(*descriptor);
        const auto destination=layout.counting?0:arg(layout.common_buffer?1:0);
        const auto capacity=layout.counting?0:layout.unbounded?output_limit:arg(layout.common_buffer?2:1);
        const auto limit=layout.limited?arg(layout.common_buffer?3:2):capacity;
        const auto* owner=crt_output_format::provider(descriptor->family);
        const auto fmt=arg(layout.format_index),options=printf_options(arg,layout.common,owner,memory,runtime_.builtin_images,false);
        if(!fmt || (layout.common && (options&~X64ARM_CRT_PRINTF_OPTIONS_MASK)) || (layout.limited && !limit) ||
           (!layout.counting && ((layout.secure && (!destination || !capacity)) || (!destination && capacity))))return false;
        auto locale_handle=layout.common || layout.explicit_locale?arg(layout.format_index+1):0;
        if(!locale_handle)locale_handle=selected_crt_locale(tid,owner?owner->module:std::string_view{}).address;
        static const CrtLocaleObject initial_locale{};const auto* locale=&initial_locale;
        if(locale_handle){const auto found=runtime_.crt_locales.find(locale_handle);if(found==runtime_.crt_locales.end())return false;locale=&found->second;}
        std::u16string specification;
        const auto formatted=format_arguments(state,memory,arg,layout,fmt,options,owner!=nullptr,false,0,*locale,specification);
        // errno、無效參數回呼及故障都交回既有 provider；此時還沒有客體副作用。
        if(formatted.encoding_error || formatted.failed)return false;
        result=formatted.text.size();
        const auto sp=state.reg(Gpr::Rsp);
        if(sp>UINT64_MAX-8)return false;
        (void)memory.load(GuestAddress{sp},64);
        if(!layout.counting && (destination || capacity)){
            auto output=format_buffer_output(formatted,layout,capacity,limit,options,false);
            if(output.invalid_parameter || output.errno_after_write || output.bytes.size()>UINT64_MAX-destination)return false;
            if(destination<sp+8 && destination+output.bytes.size()>sp)return false;
            // 先驗證全部輸出視窗，排除 COW、可執行寫入與外部 backing。
            // 提交只寫已借用的原生頁，不改映射、不在半途回報「尚未處理」。
            for(std::size_t offset=0;offset<output.bytes.size();){
                const auto window=memory.native_window(GuestAddress{destination+offset},2);
                if(!window.data || !window.after)return false;
                const auto count=std::min(window.after,output.bytes.size()-offset);
                chunks.push_back({window.data,count});offset+=count;
            }
            result=output.result;bytes=std::move(output.bytes);
        }
    }catch(const MemoryFault&){return false;}
     catch(const HostCallFault&){return false;}
     catch(const FormatError&){return false;}
     catch(const std::bad_alloc&){return false;}
    std::size_t offset=0;
    for(const auto& chunk:chunks){std::memcpy(chunk.data,bytes.data()+offset,chunk.size);offset+=chunk.size;}
    call->return_to(state,result);return true;
}
#endif
std::optional<std::uint32_t> WindowsServices::invoke_crt_format(GuestState& state,GuestMemory& memory,
                                                          const WindowsServiceDescriptor& service,const WindowsCall& arg){
    std::uint64_t result=0;
    const auto layout=crt_format_layout(service);
    const auto [common,common_stream,common_buffer,stream,standard_output,counting,
                wide,secure,limited,unbounded,va,underscore,format_index,console,positional,explicit_locale,counted]=layout;
    const auto destination=stream || counting || console?0:arg(common_buffer?1:0),capacity=stream || counting || console?0:unbounded?output_limit:arg(common_buffer?2:1);
    const auto limit=limited?arg(common_buffer?3:2):capacity;const auto fmt=arg(format_index);
    const auto* owner=crt_output_format::provider(service.family);
    const auto options=printf_options(arg,common,owner,memory,runtime_.builtin_images,x86_);
    const auto invalid_format=[&](unsigned error)->std::optional<std::uint32_t>{
        if(destination && capacity)memory.store(GuestAddress{destination},wide?16:8,0);memory.store(GuestAddress{runtime_.errno_cell},32,error);
        if(current_invalid_parameter_handler()){start_callbacks(state,memory,{{current_invalid_parameter_handler(),{0,0,0,0,0}}},Continuation::Return,UINT32_MAX);return std::nullopt;}return 0xc0000417U;
    };
    const auto target=stream?(standard_output?runtime_base_.value+0x880:crt_stream(common_stream?arg(1):arg(0))):0;
    CrtIoScope scope(*this,state,memory,target,console);if(!scope)return std::nullopt;
    // fwrite 可等待管線騰出空間；續行取回同一次輸出的結果，避免再做 %n 寫回。
    const auto pipe_write=[&](std::vector<std::uint8_t> bytes,std::uint64_t count){
        try{
            return nested_continuation(state,memory,"CrtFormatPipeWrite",
                [this,service,target,count,bytes=std::move(bytes)](GuestState& saved,GuestMemory& mem)
                        ->service_callback::Task<std::optional<std::uint32_t>>{
                    const WindowsCall call(saved,mem,service);
                    GuestScratch scratch(*this,mem,saved);
                    auto value=count;
                    if(!bytes.empty()){
                        const auto source=scratch.allocate(bytes.size());
                        if(!source){mem.store(GuestAddress{runtime_.errno_cell},32,12);value=UINT32_MAX;}
                        else{
                            mem.write(GuestAddress{source},bytes);
                            const auto written=co_await service_callback::call_value(resolve("ucrtbase.dll","fwrite").value,{source,1,bytes.size(),target});
                            if(written!=bytes.size())value=UINT32_MAX;
                        }
                    }
                    call.return_to(saved,value);co_return std::nullopt;
                });
        }catch(const service_callback::Suspended&){scope.operation.reset();throw;}
    };
    auto* file=stream?crt_file(target):nullptr;
    const auto handle=file?files_.find(file->os_handle):files_.end();
    const bool pipe=handle!=files_.end() && handle->second.pipe;
    if(pipe && service_callback::completed(this,threads_.current,"CrtFormatPipeWrite",state))return pipe_write({},0);
    if(file && (!import_crt_lowio(memory,*file) || (!wide && file->text && (file->lowio_extended&3U))))return invalid_format(22);
    if(!fmt)return invalid_format(22);
    if(common && (options&~X64ARM_CRT_PRINTF_OPTIONS_MASK))throw HostCallFault("CRT formatter 收到未知 UCRT options");
    auto locale_handle=common || explicit_locale?arg(format_index+1):0;
    if(!locale_handle)locale_handle=selected_crt_locale(threads_.current,owner?owner->module:std::string_view{}).address;
    static const CrtLocaleObject initial_locale{};const auto* locale=&initial_locale;
    if(locale_handle){const auto found=runtime_.crt_locales.find(locale_handle);if(found==runtime_.crt_locales.end())return invalid_format(22);locale=&found->second;}
    if(limited && !destination && !capacity && !limit){arg.return_to(state,0);return std::nullopt;}
    if(!stream && !counting && !console && ((secure && (!destination || !capacity)) || (!destination && capacity)))return invalid_format(22);
    if(limited && !limit){memory.store(GuestAddress{destination},wide?16:8,0);arg.return_to(state,UINT32_MAX);return std::nullopt;}
    std::u16string specification;Formatted formatted;
    try {formatted=format_arguments(state,memory,arg,layout,fmt,options,owner!=nullptr,x86_,runtime_base_.value+X64ARM_CRT_PRINTF_COUNT_OFFSET,*locale,specification);
    }catch(const FormatError& error){
        // 無效格式會進入 invalid parameter 處理（多半終止程序）；保留格式字串供相容性診斷。
        std::fprintf(stderr,"crt_format_invalid pid=%u symbol=%.*s errno=%u format=%s\n",process_id(),static_cast<int>(service.symbol.size()),service.symbol.data(),error.code,utf16_to_utf8(specification.substr(0,240)).c_str());
        return invalid_format(error.code);}
    const auto& text=formatted.text;if(formatted.encoding_error)memory.store(GuestAddress{runtime_.errno_cell},32,formatted.encoding_error);
    result=formatted.failed?UINT32_MAX:text.size();
    if(console){
        const auto error=text.empty()?0:write_crt_console(text,wide);
        if(error){memory.store(GuestAddress{runtime_.errno_cell},32,error==109?32:9);result=UINT32_MAX;}
    }else if(!stream && !counting){
        if(!destination && !capacity){arg.return_to(state,result);return std::nullopt;}
        const auto output=format_buffer_output(formatted,layout,capacity,limit,options,x86_);
        if(output.invalid_parameter)return invalid_format(output.invalid_parameter);
        if(capacity)memory.write(GuestAddress{destination},output.bytes);
        if(output.errno_after_write)memory.store(GuestAddress{runtime_.errno_cell},32,output.errno_after_write);
        result=output.result;
    }else if(stream){
        std::uint64_t written=0;
        if(wide && pipe){
            const auto ansi=file->text && crt_lowio::text_mode(file->lowio_extended)==crt_lowio::TextMode::Ansi;
            auto bytes=crt_wide_stream_bytes(text,ansi?std::optional{current_crt_locale(state,memory).categories[2].codepage}:std::nullopt);
            if(bytes)return pipe_write(std::move(*bytes),result);
            file->error=true;memory.store(GuestAddress{runtime_.errno_cell},32,42);
        }else if(wide)written=write_crt_wide_stream(state,memory,target,text);
        else{
            std::vector<std::uint8_t> bytes(text.begin(),text.end());
            if(pipe)return pipe_write(std::move(bytes),result);
            written=write_crt_stream(memory,target,bytes);
        }
        if(written!=text.size())result=UINT32_MAX;
    }
    arg.return_to(state,result);return std::nullopt;
}

// 服務登錄稽核：把合併後的延伸描述表、各群組的排重結果與路由一次輸出成 JSON。只讀取靜態資料，不需要客體程式。
void WindowsServices::audit_runtime_services(std::ostream& out) {
    const auto& catalog=runtime_catalog();const std::span<const WindowsServiceDescriptor> table=catalog.table;const auto& audit=catalog.audit;
    const auto text=[&](std::string_view value){out<<'"';for(const char c:value){if(c=='"' || c=='\\')out<<'\\';out<<c;}out<<'"';};
    const auto abi=[&](const WindowsServiceDescriptor& d){
        out<<"\"args\":"<<d.arguments<<",\"wide\":"<<d.wide_arguments<<",\"aggregate\":"<<d.aggregate_arguments<<",\"narrow\":"<<d.narrow_arguments
           <<",\"caller_cleanup\":"<<(d.caller_cleanup?"true":"false");
    };
    const auto same_abi=[](const WindowsServiceDescriptor& a,const WindowsServiceDescriptor& b){
        return a.arguments==b.arguments && a.wide_arguments==b.wide_arguments && a.aggregate_arguments==b.aggregate_arguments &&
            a.narrow_arguments==b.narrow_arguments && a.caller_cleanup==b.caller_cleanup;
    };
    std::vector<std::size_t> kept(audit.groups.size()),dropped(audit.groups.size());
    for(const auto group:audit.origin)++kept[group];for(const auto& item:audit.dropped)++dropped[item.group];
    out<<"{\"schema\":1,\"count\":"<<table.size()<<",\"groups\":[";
    for(std::size_t g=0;g<audit.groups.size();++g){
        out<<(g?",":"")<<"\n{\"index\":"<<g<<",\"name\":";text(audit.groups[g]);
        out<<",\"unique\":"<<(audit.unique[g]?"true":"false")<<",\"kept\":"<<kept[g]<<",\"dropped\":"<<dropped[g]<<",\"handler\":";
        text(runtime_handler_name(catalog.group_handlers[g]));out<<'}';
    }
    out<<"],\"services\":[";std::size_t mismatches=0;
    for(std::size_t i=0;i<table.size();++i){
        const auto& d=table[i];out<<(i?",":"")<<"\n{\"index\":"<<i<<",\"family\":";text(d.family);out<<",\"symbol\":";text(d.symbol);out<<',';abi(d);
        const auto group_route=catalog.group_handlers[audit.origin[i]];const auto declared=catalog.route(i);mismatches+=group_route!=declared;
        out<<",\"group\":"<<audit.origin[i]<<",\"route\":";text(runtime_handler_name(declared));
        if(group_route!=declared){out<<",\"group_route\":";text(runtime_handler_name(group_route));}out<<'}';
    }
    out<<"],\"dropped\":[";bool first=true;std::size_t conflicts=0;
    for(const auto& item:audit.dropped){
        const auto& winner=table[item.kept];const bool conflict=!same_abi(item.descriptor,winner);conflicts+=conflict;
        out<<(first?"":",")<<"\n{\"family\":";text(item.descriptor.family);out<<",\"symbol\":";text(item.descriptor.symbol);out<<',';abi(item.descriptor);
        out<<",\"group\":"<<item.group<<",\"kept_index\":"<<item.kept<<",\"kept_group\":"<<audit.origin[item.kept]
           <<",\"abi_conflict\":"<<(conflict?"true":"false")<<'}';first=false;
    }
    out<<"],\"abi_conflicts\":"<<conflicts<<",\"route_overrides\":"<<mismatches<<"}\n";
}

// 主程式內嵌清單（RT_MANIFEST，ID 1）的 supportedOS 決定 GetVersion(Ex) 等看到的版本：Windows 10／11 → 10.0、只到 8.1 → 6.3.9600、
// 未宣告 → 6.2.9200。只讀映像的資源目錄；目錄或清單格式不合法時視同未宣告，與 Windows 載入器相同不中止程序。
// X64ARM_OS_VERSION_SHIM=0 一律回報真實版本供對照。
void WindowsServices::resolve_compat_version(const GuestMemory& memory){
    compat_version_={windows_version_major,windows_version_minor,windows_version_build};
    dwm_composition_aware_=false;
    static const bool enabled=[]{const auto* value=std::getenv("X64ARM_OS_VERSION_SHIM");return !value || std::string_view(value)!="0";}();
    if(!runtime_.image.base || !runtime_.image.size)return;
    // 主程式資源（類型、ID）的第一個語言項目：回傳資料與該項目的語言 ID。
    const auto resource=[&](std::uint64_t type,std::uint64_t id,std::uint16_t& language)->std::vector<std::uint8_t>{
        try{
            const std::uint64_t keys[]{type,id};
            const auto found=find_resource_entry(memory,runtime_.image.base,runtime_.image.size,keys,true);
            if(!found.present || found.depth!=2 || !found.directory)return {};
            const auto count=memory.load(GuestAddress{found.address+12},16)+memory.load(GuestAddress{found.address+14},16);
            if(!count)return {};
            language=static_cast<std::uint16_t>(memory.load(GuestAddress{found.address+16},32));
            const auto target=memory.load(GuestAddress{found.address+16+4},32);
            if(target&0x80000000U)return {};
            const auto entry=found.root+target;
            const auto rva=memory.load(GuestAddress{entry},32),size=memory.load(GuestAddress{entry+4},32);
            if(!size || size>1024U*1024U || rva+size>runtime_.image.size)return {};
            std::vector<std::uint8_t> bytes(size);memory.read(GuestAddress{runtime_.image.base+rva},bytes);return bytes;
        }catch(const std::exception&){return {};}
    };
    std::uint16_t manifest_language{},version_language{};
    const auto manifest=resource(24,1,manifest_language);
    // ANSI 碼頁：診斷覆寫 X64ARM_ANSI_CODEPAGE（數字），否則清單宣告 UTF-8 時為 65001，再依版本資源語言。
    std::uint32_t page=0;
    if(const auto* forced=std::getenv("X64ARM_ANSI_CODEPAGE");forced && *forced && std::string_view(forced)!="auto"){
        char* end=nullptr;const auto value=std::strtoul(forced,&end,10);if(end && !*end)page=static_cast<std::uint32_t>(value);
    }
    if(!page && !manifest.empty())page=process_manifest::active_codepage(manifest);
    if(!page){const auto version=resource(16,1,version_language);if(!version.empty())page=ansi_codepage_for_language(version_resource_language(version,version_language));}
    set_process_ansi_codepage(page?page:65001U);
    const unsigned supported=manifest.empty()?0U:process_manifest::supported_os(manifest);
    dwm_composition_aware_=supported>=80;
    if(!enabled)return;
    if(supported>=100)return;
    compat_version_=supported>=81?CompatibilityVersion{6,3,9600}:CompatibilityVersion{6,2,9200};
}

}
