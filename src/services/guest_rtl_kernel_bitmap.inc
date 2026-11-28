// RTL_BITMAP 的 SizeOfBitMap 為 ULONG，Buffer 為指向 ULONG 陣列的客體指標。
#ifdef __x86_64__
#define BITMAP_HEADER rcx
#define BITMAP_WORD [rcx+rax*4]
#define BITMAP_BUFFER rsi
#define BITMAP_OUT rdi
#define BITMAP_RETURN ret
#else
#define BITMAP_HEADER ecx
#define BITMAP_WORD [ecx+eax*4]
#define BITMAP_BUFFER esi
#define BITMAP_OUT edi
#define BITMAP_RETURN ret 8
#endif

.macro bitmap_bit name, op
entry \name
#ifndef __x86_64__
    mov ecx, [esp+4]
    mov edx, [esp+8]
#endif
    xor eax, eax
    cmp edx, [BITMAP_HEADER]
    jae 1f
#ifdef __x86_64__
    mov rcx, [rcx+8]
#else
    mov ecx, [ecx+4]
#endif
    mov eax, edx
    shr eax, 5
    and edx, 31
    \op dword ptr BITMAP_WORD, edx
    .ifc \op,bt
        setc al
        movzx eax, al
    .endif
1:
    BITMAP_RETURN
end \name
.endm
bitmap_bit RtlSetBit, bts
bitmap_bit RtlClearBit, btr
bitmap_bit RtlTestBit, bt

entry RtlFindFirstRunClear
#ifdef __x86_64__
    push rbx
    push rsi
    push rdi
    mov rdi, rdx
    mov rsi, [rcx+8]
#else
    push ebx
    push esi
    push edi
    mov ecx, [esp+16]
    mov edi, [esp+20]
    mov esi, [ecx+4]
#endif
    mov ecx, [BITMAP_HEADER]
    xor edx, edx               // 目前 ULONG 的起始位元
    test ecx, ecx
    jz 6f
1:
    mov ebx, [BITMAP_BUFFER]
    mov eax, ebx
    not eax
    bsf eax, eax
    jnz 2f
    cmp ecx, 32
    jbe 6f
    add BITMAP_BUFFER, 4
    add edx, 32
    sub ecx, 32
    jmp 1b
2:
    cmp eax, ecx               // 略過末字超出 SizeOfBitMap 的填充位元
    jae 6f
    add eax, edx
    xchg eax, ebx              // EBX 保留第一個零的位置，EAX 為原始字
    // x & (x+1) 清除最低連續的 1，留下第一個零之後可能結束此區段的 1。
    inc eax
    and eax, [BITMAP_BUFFER]
3:
    bsf eax, eax
    jnz 4f
    cmp ecx, 32
    jbe 5f
    add BITMAP_BUFFER, 4
    add edx, 32
    sub ecx, 32
    mov eax, [BITMAP_BUFFER]
    jmp 3b
4:
    cmp eax, ecx
    jbe 7f
5:
    mov eax, ecx
7:
    add eax, edx
    sub eax, ebx
    jmp 8f
6:
    xor ebx, ebx
    xor eax, eax
8:
    mov [BITMAP_OUT], ebx
    pop BITMAP_OUT
    pop BITMAP_BUFFER
#ifdef __x86_64__
    pop rbx
#else
    pop ebx
#endif
    BITMAP_RETURN
end RtlFindFirstRunClear
#undef BITMAP_HEADER
#undef BITMAP_WORD
#undef BITMAP_BUFFER
#undef BITMAP_OUT
#undef BITMAP_RETURN
