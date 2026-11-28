#pragma once
#include "x64arm/cpu_features.hpp"
#include "x64arm/windows_version.hpp"

namespace x64arm {
// PF_FASTFAIL_AVAILABLE 由 Windows 的 int 29h 派送支援決定，其餘特徵採客體 CPU 的設定。
inline constexpr bool windows_fast_fail_available=windows_version_major>6 ||
    (windows_version_major==6 && windows_version_minor>=2);
inline bool windows_processor_feature(std::uint32_t feature,bool x86){
    return feature==23?windows_fast_fail_available:virtual_processor_feature(feature,x86);
}
}
