// PREFIX_TABLE 與 UNICODE_PREFIX_TABLE 的樹根串列以表頭自身結尾。
#ifdef __x86_64__
#define P 8
#define T rcx
#define N rax
#define X rdx
#define END_INIT ret
#define END_NEXT ret
#else
#define P 4
#define T ecx
#define N eax
#define X edx
#define END_INIT ret 4
#define END_NEXT ret 8
#endif
.macro prefix_init name, tag
entry \name
#ifndef __x86_64__
    mov T, [esp+4]
#endif
    mov dword ptr [T], \tag
    mov [T+P], T
.if \tag == 0x800
    xor eax, eax
    mov [T+2*P], N
.endif
    END_INIT
end \name
.endm
prefix_init PfxInitialize, 0x200
prefix_init RtlInitializeUnicodePrefix, 0x800

entry RtlNextUnicodePrefix
#ifndef __x86_64__
    mov T, [esp+4]
    mov edx, [esp+8]
#endif
    test dl, dl
    jnz 1f
    mov N, [T+2*P]
    test N, N
    jz 1f
    mov N, [N+2*P]
    cmp word ptr [N], 0x803
    je 6f
    // 同名變體已走完，從主節點尋找中序後繼。
    add N, 3*P
    mov X, [N+2*P]
    test X, X
    jnz 4f
2:
    mov X, [N]
    cmp X, N
    je 3f
    cmp [X+P], N
    mov N, X
    jne 2b
    sub N, 3*P
    jmp 6f
3:
    mov N, [N-2*P]
    jmp 5f
1:
    mov N, [T+P]
5:
    cmp N, T
    je 7f
    lea X, [N+3*P]
4:
    lea N, [X-3*P]
    mov X, [X+P]
    test X, X
    jnz 4b
6:
    mov [T+2*P], N
    END_NEXT
7:
    xor eax, eax
    END_NEXT
end RtlNextUnicodePrefix
#undef END_NEXT
#undef END_INIT
#undef T
#undef N
#undef X
#undef P
