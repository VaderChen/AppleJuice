#include "nt_time_bias.h"

// 偏差與輸入均保留完整 64 位元，先讀取後寫回，允許輸入與輸出重疊。
.macro nt_time_convert name, low_op, high_op
entry \name
#ifdef __x86_64__
    mov rax, [rcx]
    \low_op rax, qword ptr [X64ARM_TIME_ZONE_BIAS_ADDRESS]
    mov [rdx], rax
    xor eax, eax
    ret
#else
    push esi
1:
    mov ecx, dword ptr [X64ARM_TIME_ZONE_BIAS_ADDRESS + 4]
    mov edx, dword ptr [X64ARM_TIME_ZONE_BIAS_ADDRESS]
    cmp ecx, dword ptr [X64ARM_TIME_ZONE_BIAS_ADDRESS + 8]
    jne 1b
    mov eax, [esp+8]
    mov esi, [eax]
    mov eax, [eax+4]
    \low_op esi, edx
    \high_op eax, ecx
    mov ecx, [esp+12]
    mov [ecx], esi
    mov [ecx+4], eax
    pop esi
    xor eax, eax
    ret 8
#endif
end \name
.endm

nt_time_convert RtlLocalTimeToSystemTime, add, adc
nt_time_convert RtlSystemTimeToLocalTime, sub, sbb
