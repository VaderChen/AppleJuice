#pragma once
#include "crt_float_token.hpp"
#include "windows_locale_data.hpp"
#include "windows_math_environment.hpp"
#include <cmath>
#include "msvcp_legacy_decimal.h"
#include "msvcp_legacy_decimal_exports.hpp"
#include <cerrno>
#include <cstdlib>
#include <new>
#include <string>
#ifdef __APPLE__
#include <xlocale.h>
#endif
#include <locale.h>

namespace x64arm::legacy_decimal {
struct Parsed {double value;std::uint64_t end;std::uint32_t error;};
inline Parsed parse(const GuestMemory& memory,std::uint64_t source,unsigned width,const CrtLocaleObject& locale){
    const auto [token,end]=crt_float::read_token(memory,source,width,locale,false);
    if(token.empty())return {0,source,0};
    static const auto classic=newlocale(LC_NUMERIC_MASK,"C",nullptr);
    if(!classic)throw std::bad_alloc();
    // 早期 CRT 以最接近值組成 binary64；有值的次正規數也算轉換成功。
    // 外層仍在客體的捨入模式下做尺度與 float 縮窄。
    WindowsMathEnvironment nearest(0);
    const auto value=strtod_l(token.c_str(),nullptr,classic);
    return {value,end,errno==ERANGE && (value==0 || std::isinf(value))?34U:0U};
}
}
