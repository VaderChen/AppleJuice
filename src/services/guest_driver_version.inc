#include "../../include/x64arm/windows_version.hpp"

#ifdef __x86_64__
#define VERSION_RET(n) ret
#else
#define VERSION_RET(n) ret n
#endif

// 舊查詢一律回傳 4.0，能力查詢以客體 NT 實際支援的版本為上限。
entry CM_Get_Version
    mov eax, X64ARM_CM_LEGACY_VERSION
    ret
end CM_Get_Version

entry CM_Is_Version_Available
#ifndef __x86_64__
    mov ecx, [esp+4]
#endif
    xor eax, eax
    cmp cx, X64ARM_NT_VERSION_PAIR
    setbe al
    VERSION_RET(4)
end CM_Is_Version_Available

entry IoIsWdmVersionAvailable
#ifdef __x86_64__
    movzx eax, cl
    movzx edx, dl
#else
    movzx eax, byte ptr [esp+4]
    movzx edx, byte ptr [esp+8]
#endif
    shl eax, 8
    or eax, edx
    cmp eax, X64ARM_WDM_VERSION
    setbe al
    movzx eax, al
    VERSION_RET(8)
end IoIsWdmVersionAvailable

// NTDDI 的高兩個位元組是作業系統主、次版本；Service Pack 另由專用入口比對。
entry RtlIsNtDdiVersionAvailable
#ifndef __x86_64__
    mov ecx, [esp+4]
#endif
    shr ecx, 16
    xor eax, eax
    cmp ecx, X64ARM_NT_VERSION_PAIR
    setbe al
    VERSION_RET(4)
end RtlIsNtDdiVersionAvailable

entry RtlIsServicePackVersionInstalled
#ifndef __x86_64__
    mov ecx, [esp+4]
#endif
    mov edx, ecx
    shr edx, 16
    xor eax, eax
    cmp edx, X64ARM_NT_VERSION_PAIR
    jne 1f
    movzx edx, ch
    cmp edx, X64ARM_NT_SERVICE_PACK
    setbe al
1:  VERSION_RET(4)
end RtlIsServicePackVersionInstalled

.macro driver_version_output reg, offset, value
#ifdef __x86_64__
    test \reg, \reg
    jz 1f
    mov dword ptr [\reg], \value
#else
    mov ecx, [esp+\offset]
    test ecx, ecx
    jz 1f
    mov dword ptr [ecx], \value
#endif
1:
.endm

entry PsGetVersion
    driver_version_output rcx, 4, X64ARM_NT_MAJOR_VERSION
    driver_version_output rdx, 8, X64ARM_NT_MINOR_VERSION
    driver_version_output r8, 12, X64ARM_NT_BUILD_NUMBER
    xor eax, eax
#ifdef __x86_64__
    test r9, r9
    jz 1f
    mov qword ptr [r9], rax
    mov qword ptr [r9+8], rax
#else
    mov ecx, [esp+16]
    test ecx, ecx
    jz 1f
    mov [ecx], eax
    mov [ecx+4], eax
#endif
1:  VERSION_RET(16)
end PsGetVersion

entry RtlGetSuiteMask
    mov eax, dword ptr [X64ARM_SHARED_SUITE_MASK]
    ret
end RtlGetSuiteMask

entry RtlGetNtProductType
#ifdef __x86_64__
    test rcx, rcx
    jz 1f
    mov eax, dword ptr [X64ARM_SHARED_PRODUCT_TYPE]
    mov [rcx], eax
#else
    mov ecx, [esp+4]
    test ecx, ecx
    jz 1f
    mov eax, dword ptr [X64ARM_SHARED_PRODUCT_TYPE]
    mov [ecx], eax
#endif
1:  mov eax, 1
    VERSION_RET(4)
end RtlGetNtProductType

entry ExVerifySuite
#ifndef __x86_64__
    mov ecx, [esp+4]
#endif
    xor eax, eax
    cmp ecx, 32
    jae 1f
    mov edx, dword ptr [X64ARM_SHARED_SUITE_MASK]
    bt edx, ecx
    setc al
1:  VERSION_RET(4)
end ExVerifySuite

entry MmIsThisAnNtAsSystem
    mov edx, dword ptr [X64ARM_SHARED_PRODUCT_TYPE]
    sub edx, 2
    xor eax, eax
    cmp edx, 1
    setbe al
    ret
end MmIsThisAnNtAsSystem

#undef VERSION_RET
