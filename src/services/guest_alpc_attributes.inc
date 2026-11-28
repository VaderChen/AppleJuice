// 三個入口共享同一段無宿主呼叫的大小計算。ECX 是屬性遮罩，EAX 是傳回值。
.macro alpc_field flag, bytes32, bytes64
    test ecx, \flag
    jz 9f
#ifdef __x86_64__
    add eax, \bytes64
#else
    add eax, \bytes32
#endif
9:
.endm

.macro alpc_size
    mov eax, 8
#define ALPC_FIELD(mask,win32,win64) alpc_field mask, win32, win64
#include "alpc_attribute_layout.inc"
#undef ALPC_FIELD
.endm

entry AlpcGetHeaderSize
#ifndef __x86_64__
    mov ecx, [esp+4]
#endif
    alpc_size
#ifdef __x86_64__
    ret
#else
    ret 4
#endif
end AlpcGetHeaderSize

entry AlpcInitializeMessageAttribute
#ifndef __x86_64__
    mov ecx, [esp+4]
#endif
    alpc_size
#ifdef __x86_64__
    mov [r9], rax
    cmp r8, rax
    jb 2f
    test rdx, rdx
    jz 1f
    mov [rdx], ecx
    mov dword ptr [rdx+4], 0
#else
    mov edx, [esp+16]
    mov [edx], eax
    cmp [esp+12], eax
    jb 2f
    mov edx, [esp+8]
    test edx, edx
    jz 1f
    mov [edx], ecx
    mov dword ptr [edx+4], 0
#endif
1:  xor eax, eax
    jmp 3f
2:
    mov eax, 0xc0000023
3:
#ifdef __x86_64__
    ret
#else
    ret 16
#endif
end AlpcInitializeMessageAttribute

entry AlpcGetMessageAttribute
#ifdef __x86_64__
    mov r10, rcx
#else
    mov edx, [esp+8]
#endif
    xor eax, eax
    test edx, 0xfe000000
    jz 1f
    lea ecx, [edx-1]
    test ecx, edx
    jnz 1f
#ifdef __x86_64__
    mov ecx, [r10]
#else
    mov eax, [esp+4]
    mov ecx, [eax]
    xor eax, eax
#endif
    test ecx, edx
    jz 1f
    // 比所求屬性優先的已配置欄位，決定它相對於緩衝區的位置。
    add edx, edx
    neg edx
    and ecx, edx
    alpc_size
#ifdef __x86_64__
    add rax, r10
#else
    add eax, [esp+4]
#endif
1:
#ifdef __x86_64__
    ret
#else
    ret 8
#endif
end AlpcGetMessageAttribute
