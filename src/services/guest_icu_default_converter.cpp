// UTF-8 預設碼頁的 ASCII 複製直接在客體執行；其他輸入交由同一程序的原生 ICU 轉換。
#include "icu_default_converter_layout.hpp"
#include <unicode/ustring.h>

using namespace x64arm::icu_default_converter;
extern "C" { View x64arm_default_converter{}; }

namespace {
template<class Fn>
Fn fallback(Function function) {
    return reinterpret_cast<Fn>(static_cast<uintptr_t>(x64arm_default_converter.fallback[static_cast<unsigned>(function)]));
}

template<class Target, class Source>
bool copy_ascii(Target* dest, const Source* src, int32_t limit) {
    if (!x64arm_default_converter.ascii_utf8 || !src || !dest) return false;
    if (limit < 0) { *dest = 0; return true; }
    int32_t count = 0;
    while (count < limit && src[count]) {
        if (static_cast<uint32_t>(src[count]) > 0x7f) return false;
        ++count;
    }
    for (int32_t i = 0; i < count; ++i) dest[i] = static_cast<Target>(src[i]);
    if (count < limit) dest[count] = 0;
    return true;
}
}

U_CAPI const char* U_EXPORT2 ucnv_getDefaultName() {
    if (x64arm_default_converter.name[0]) return x64arm_default_converter.name;
    return fallback<decltype(&ucnv_getDefaultName)>(Function::ucnv_getDefaultName)();
}
U_CAPI char* U_EXPORT2 u_austrcpy(char* dest, const UChar* src) {
    if (copy_ascii(dest, src, INT32_MAX)) return dest;
    return fallback<decltype(&u_austrcpy)>(Function::u_austrcpy)(dest, src);
}
U_CAPI char* U_EXPORT2 u_austrncpy(char* dest, const UChar* src, int32_t limit) {
    if (copy_ascii(dest, src, limit)) return dest;
    return fallback<decltype(&u_austrncpy)>(Function::u_austrncpy)(dest, src, limit);
}
U_CAPI UChar* U_EXPORT2 u_uastrcpy(UChar* dest, const char* src) {
    if (copy_ascii(dest, src, INT32_MAX)) return dest;
    return fallback<decltype(&u_uastrcpy)>(Function::u_uastrcpy)(dest, src);
}
U_CAPI UChar* U_EXPORT2 u_uastrncpy(UChar* dest, const char* src, int32_t limit) {
    if (copy_ascii(dest, src, limit)) return dest;
    return fallback<decltype(&u_uastrncpy)>(Function::u_uastrncpy)(dest, src, limit);
}
