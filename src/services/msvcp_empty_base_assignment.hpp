#pragma once
#include <string_view>

namespace x64arm::msvcp_empty_base_assignment {
using std::string_view;
struct Entry {
    string_view x86, x64;
    unsigned first_version;
    bool vc140_shared_spelling = false;

    constexpr string_view name(string_view dll, bool win32) const {
        return win32 || (vc140_shared_spelling && dll == "msvcp140.dll") ? x86 : x64;
    }
    constexpr bool available(unsigned version, bool win32) const {
        return version >= first_version && (win32 || version >= 80);
    }
};
inline constexpr Entry entries[] = {
    {"??4?$_Iosb@H@std@@QAEAAV01@ABV01@@Z", "??4?$_Iosb@H@std@@QEAAAEAV01@AEBV01@@Z", 70},
    // VC14 的一般 DLL 在兩種架構下匯出同名的移動賦值，系統 DLL 則依架構修飾。
    {"??4?$_Iosb@H@std@@QAEAAV01@$$QAV01@@Z", "??4?$_Iosb@H@std@@QEAAAEAV01@$$QEAV01@@Z", 140, true},
    {"??4_Crt_new_delete@std@@QAEAAU01@ABU01@@Z", "??4_Crt_new_delete@std@@QEAAAEAU01@AEBU01@@Z", 140},
    {"??4_Crt_new_delete@std@@QAEAAU01@$$QAU01@@Z", "??4_Crt_new_delete@std@@QEAAAEAU01@$$QEAU01@@Z", 140},
};
inline constexpr bool family(string_view symbol) {
    return symbol.starts_with("??4?$_Iosb@H@std@@") || symbol.starts_with("??4_Crt_new_delete@std@@");
}
inline constexpr bool supports(string_view dll, unsigned version, string_view symbol, bool win32) {
    for (const auto& entry : entries)
        if (entry.available(version, win32) && entry.name(dll, win32) == symbol) return true;
    return false;
}
}
