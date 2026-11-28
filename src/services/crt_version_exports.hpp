#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace x64arm::crt_version_exports {
struct Field {
    std::string_view name, address, getter;
    unsigned index;
    constexpr unsigned offset() const { return index * sizeof(std::uint32_t); }
};
inline constexpr Field fields[]{
    {"_winver", "__p__winver", "_get_winver", 0},
    {"_winmajor", "__p__winmajor", "_get_winmajor", 1},
    {"_winminor", "__p__winminor", "_get_winminor", 2},
    {"_osver", "__p__osver", "_get_osver", 3},
    {"_osplatform", "__p__osplatform", "_get_osplatform", 4}
};
inline constexpr std::string_view modules[]{
    "msvcrt.dll", "msvcrtd.dll", "msvcr70.dll", "msvcr71.dll", "msvcr80.dll"
};
inline constexpr std::span<const Field> exports(std::string_view module, bool x86) {
    if(module=="msvcrt.dll" || module=="msvcr80.dll")return fields;
    if(x86 && (module=="msvcr70.dll" || module=="msvcr71.dll"))return fields;
    if(x86 && module=="msvcrtd.dll")return std::span(fields).first(4);
    return {};
}
inline constexpr unsigned runtime_offset=0x330;
inline constexpr auto initial_values(std::uint32_t major, std::uint32_t minor, std::uint32_t build) {
    return std::array{(major<<8)|minor,major,minor,build,std::uint32_t{2}};
}
}
