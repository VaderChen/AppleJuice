#pragma once
#include <string_view>

namespace x64arm::msvcp_position_cells {
struct Entry {
    const char *cell32,*cell64,*getter32,*getter64;
    constexpr const char* cell(bool x86) const {return x86?cell32:cell64;}
    constexpr const char* getter(bool x86) const {return x86?getter32:getter64;}
};
inline constexpr Entry bad_offset{"?_BADOFF@std@@3JB","?_BADOFF@std@@3_JB",
    "?_BADOFF_func@std@@YAABJXZ","?_BADOFF_func@std@@YAAEB_JXZ"};
inline constexpr Entry position_zero{"?_Fpz@std@@3_JA","?_Fpz@std@@3_JA",
    "?_Fpz_func@std@@YAAA_JXZ","?_Fpz_func@std@@YAAEA_JXZ"};
inline constexpr const char* const_position_zero="?_Fpz@std@@3_JB";
inline constexpr Entry accessors[]{bad_offset,position_zero};
inline constexpr bool has_accessors(std::string_view dll){return dll=="msvcp80.dll" || dll=="msvcp90.dll";}
}
