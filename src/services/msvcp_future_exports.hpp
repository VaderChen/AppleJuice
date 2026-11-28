#pragma once
#include <string_view>

namespace x64arm::msvcp_future {
using std::string_view;
struct MessageExport {
    string_view module,win32,win64;
    string_view routine="future_error_message";
    constexpr string_view name(bool x86) const { return x86 ? win32 : win64; }
};
inline constexpr MessageExport message_exports[]{
    {"msvcp110.dll","?_Future_error_map@std@@YAPBDH@Z","?_Future_error_map@std@@YAPEBDH@Z"},
    {"msvcp120.dll","?_Future_error_map@std@@YAPBDH@Z","?_Future_error_map@std@@YAPEBDH@Z"},
    {"msvcp120_app.dll","?_Future_error_map@std@@YAPBDH@Z","?_Future_error_map@std@@YAPEBDH@Z"},
    {"msvcp110.dll","?_Get_future_error_what@std@@YAPBDH@Z","?_Get_future_error_what@std@@YAPEBDH@Z","future_error_message11"},
};
inline constexpr string_view throw32="?_Throw_future_error@std@@YAXABVerror_code@1@@Z";
inline constexpr string_view throw64="?_Throw_future_error@std@@YAXAEBVerror_code@1@@Z";
inline constexpr string_view rethrow="?_Rethrow_future_exception@std@@YAXVexception_ptr@1@@Z";
constexpr string_view message_routine(string_view module,string_view symbol,bool x86) {
    for(const auto& entry:message_exports)
        if(entry.module==module && entry.name(x86)==symbol)return entry.routine;
    return {};
}
constexpr bool message_family(string_view symbol) {
    return symbol.starts_with("?_Future_error_map@") || symbol.starts_with("?_Get_future_error_what@");
}
}
