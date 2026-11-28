#include "kernel_processor_layout.h"

#ifdef __x86_64__
#define P1 rcx
#define P2 rdx
#define MASK rax
#define MASK_DEST rdx
#define RET1 ret
#define RET2 ret
#else
#define P1 ecx
#define P2 edx
#define MASK eax
#define MASK_DEST edx
#define RET1 ret 4
#define RET2 ret 8
#endif
.macro processor_arg1
#ifndef __x86_64__
    mov ecx, [esp+4]
#endif
.endm

// KAFFINITY 恰好滿一個指標寬度時，使用零位移避免 1 << 字長。
.macro processor_mask
    mov ecx, dword ptr [X64ARM_PROCESSOR_COUNT_ADDRESS]
    neg ecx
    mov MASK, -1
    shr MASK, cl
.endm

entry KeQueryActiveProcessors
    processor_mask
    ret
end KeQueryActiveProcessors

entry KeQueryActiveProcessorCount
    processor_arg1
    mov MASK_DEST, P1
    test MASK_DEST, MASK_DEST
    jz 1f
    processor_mask
    mov [MASK_DEST], MASK
1:  mov eax, dword ptr [X64ARM_PROCESSOR_COUNT_ADDRESS]
    RET1
end KeQueryActiveProcessorCount

entry KeQueryGroupAffinity
    processor_arg1
    xor eax, eax
    test cx, cx
    jnz 1f
    processor_mask
1:  RET1
end KeQueryGroupAffinity

entry KeQueryActiveProcessorCountEx
    processor_arg1
    xor eax, eax
    cmp cx, -1
    je 1f
    test cx, cx
    jnz 2f
1:  mov eax, dword ptr [X64ARM_PROCESSOR_COUNT_ADDRESS]
2:  RET1
end KeQueryActiveProcessorCountEx

entry KeQueryMaximumProcessorCount
    mov eax, dword ptr [X64ARM_PROCESSOR_COUNT_ADDRESS]
    ret
end KeQueryMaximumProcessorCount

entry KeQueryActiveGroupCount
    movzx eax, byte ptr [X64ARM_PROCESSOR_GROUP_COUNT_ADDRESS]
    ret
end KeQueryActiveGroupCount

entry KeGetCurrentProcessorNumber
#ifdef __x86_64__
    rdpid rax
#else
    rdpid eax
#endif
    ret
end KeGetCurrentProcessorNumber

entry KeGetCurrentProcessorNumberEx
    processor_arg1
#ifdef __x86_64__
    rdpid rax
#else
    rdpid eax
#endif
    test P1, P1
    jz 1f
    mov edx, eax
    shl edx, 16
    mov [P1], edx
1:  RET1
end KeGetCurrentProcessorNumberEx

entry KeGetProcessorNumberFromIndex
    processor_arg1
    cmp ecx, dword ptr [X64ARM_PROCESSOR_COUNT_ADDRESS]
    jae 1f
#ifndef __x86_64__
    mov edx, [esp+8]
#endif
    shl ecx, 16
    mov [P2], ecx
    xor eax, eax
    RET2
1:  mov eax, 0xc000000d
    RET2
end KeGetProcessorNumberFromIndex

entry KeGetProcessorIndexFromNumber
    processor_arg1
    cmp word ptr [P1], 0
    jne 1f
    movzx eax, byte ptr [P1+2]
    cmp eax, dword ptr [X64ARM_PROCESSOR_COUNT_ADDRESS]
    jb 2f
1:  mov eax, -1
2:  RET1
end KeGetProcessorIndexFromNumber

// NDIS 以四位元組值傳遞 PROCESSOR_NUMBER，群組與核心編號分別佔低 16 與高 8 位。
entry NdisCurrentGroupAndProcessor
#ifdef __x86_64__
    rdpid rax
#else
    rdpid eax
#endif
    shl eax, 16
    ret
end NdisCurrentGroupAndProcessor

entry NdisProcessorNumberToIndex
    processor_arg1
    test cx, cx
    jnz 1f
    shr ecx, 16
    movzx eax, cl
    cmp eax, dword ptr [X64ARM_PROCESSOR_COUNT_ADDRESS]
    jb 2f
1:  mov eax, -1
2:  RET1
end NdisProcessorNumberToIndex

entry ExIsProcessorFeaturePresent
    processor_arg1
    xor eax, eax
    cmp ecx, 64
    jae 1f
    mov eax, ecx
    movzx eax, byte ptr [MASK + X64ARM_PROCESSOR_FEATURES_ADDRESS]
1:  RET1
end ExIsProcessorFeaturePresent

entry KeGetRecommendedSharedDataAlignment
    mov eax, X64ARM_PROCESSOR_CACHE_ALIGNMENT
    ret
end KeGetRecommendedSharedDataAlignment
#undef P1
#undef P2
#undef MASK
#undef MASK_DEST
#undef RET1
#undef RET2
