#include "desktop_dpi.h"

// 三種 Shell 元件均配置在相同比例的虛擬桌面，與螢幕 DPI 查詢共用尺度。
.macro desktop_dpi_query name, maximum, value
entry \name
#ifndef __x86_64__
    mov ecx, [esp+4]
#endif
    xor eax, eax
    cmp ecx, \maximum
    ja 1f
    mov eax, \value
1:
#ifdef __x86_64__
    ret
#else
    ret 4
#endif
end \name
.endm

desktop_dpi_query GetDpiForShellUIComponent, 2, X64ARM_DESKTOP_DPI
desktop_dpi_query GetScaleFactorForDevice, 1, X64ARM_DESKTOP_SCALE_PERCENT

entry GetDpiForSystem
    mov eax, X64ARM_DESKTOP_DPI
    ret
end GetDpiForSystem
