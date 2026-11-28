// IPv4 的 Reserved 是尚未交付的筆數；IPv6 以單筆 Status 判斷。
// 回覆資料與 TEB 最後錯誤皆位於客體記憶體。
.macro parse_icmp name, ipv6
entry \name
#ifdef __x86_64__
    .if \ipv6
        cmp edx, 36
    .else
        cmp edx, 40
    .endif
    jb 2f
    test rcx, rcx
    jz 2f
#define ICMP_PTR rcx
#define ICMP_ERROR gs:[X64ARM_TLS_X64_ERROR_OFFSET]
#else
    mov ecx, dword ptr [esp+4]
    .if \ipv6
        cmp dword ptr [esp+8], 36
    .else
        cmp dword ptr [esp+8], 28
    .endif
    jb 2f
    test ecx, ecx
    jz 2f
#define ICMP_PTR ecx
#define ICMP_ERROR fs:[X64ARM_TLS_X86_ERROR_OFFSET]
#endif
    .if \ipv6
        mov edx, dword ptr [ICMP_PTR+28]
        mov eax, 1
        test edx, edx
        jnz 3f
    .else
        movzx eax, word ptr [ICMP_PTR+14]
        mov word ptr [ICMP_PTR+14], 0
        test eax, eax
        jnz 1f
        mov edx, dword ptr [ICMP_PTR+4]
        jmp 3f
    .endif
    jmp 1f
2:
    mov edx, 87
3:
    mov dword ptr ICMP_ERROR, edx
    xor eax, eax
1:
#ifdef __x86_64__
    ret
#else
    ret 8
#endif
end \name
.endm
parse_icmp IcmpParseReplies, 0
parse_icmp Icmp6ParseReplies, 1
#undef ICMP_ERROR
#undef ICMP_PTR
