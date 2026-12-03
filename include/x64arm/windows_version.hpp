#pragma once
// 客體與宿主的驅動版本查詢共用同一個 Windows 版本設定。
#define X64ARM_NT_MAJOR_VERSION 10
#define X64ARM_NT_MINOR_VERSION 0
#define X64ARM_NT_BUILD_NUMBER 19045
#define X64ARM_NT_REVISION 0
#define X64ARM_NT_VERSION_PAIR ((X64ARM_NT_MAJOR_VERSION << 8) | X64ARM_NT_MINOR_VERSION)
#define X64ARM_NT_SERVICE_PACK 0
#define X64ARM_CM_LEGACY_VERSION 0x0400
#define X64ARM_WDM_VERSION 0x0600
#define X64ARM_SHARED_PRODUCT_TYPE 0x7ffe0264
#define X64ARM_SHARED_SUITE_MASK 0x7ffe02d0

#if defined(__cplusplus) && !defined(__ASSEMBLER__)
#include <cstdint>

namespace x64arm {
inline constexpr std::uint32_t windows_version_major=X64ARM_NT_MAJOR_VERSION;
inline constexpr std::uint32_t windows_version_minor=X64ARM_NT_MINOR_VERSION;
inline constexpr std::uint32_t windows_version_build=X64ARM_NT_BUILD_NUMBER;
inline constexpr std::uint32_t windows_version_revision=X64ARM_NT_REVISION;
// Windows 10 Professional 是工作站，提供單一互動工作階段的終端服務。
inline constexpr std::uint32_t windows_product_type=1;
inline constexpr std::uint32_t windows_suite_mask=0x10 | 0x100; // TerminalServer、SingleUserTS
}
#endif
