// SID_AND_ATTRIBUTES 的第二欄固定為 DWORD；Win64 的尾端填補保留呼叫端原值。
#ifdef __x86_64__
#define SRC_ARRAY rbx
#define DST_ARRAY rbp
#define SID_PTR rsi
#define AREA rdi
#define SP rsp
#define INDEX rcx
#define ACC rax
#define PTR_BYTES 8
#else
#define SRC_ARRAY ebx
#define DST_ARRAY ebp
#define SID_PTR esi
#define AREA edi
#define SP esp
#define INDEX ecx
#define ACC eax
#define PTR_BYTES 4
#endif

entry RtlCopySidAndAttributesArray
    push SRC_ARRAY
    push DST_ARRAY
    push SID_PTR
    push AREA
#ifdef __x86_64__
    mov SRC_ARRAY, rdx
    mov DST_ARRAY, r9
    mov AREA, [SP+72]
    push r8
    push rcx
#else
    mov SRC_ARRAY, [SP+24]
    mov DST_ARRAY, [SP+32]
    mov AREA, [SP+36]
    push dword ptr [SP+28]
    push dword ptr [SP+24]
#endif
    // 區域變數依序保存剩餘筆數與剩餘 SID 空間。
    cmp dword ptr [SP], 0
    je Lsid_done
Lsid_next:
    mov SID_PTR, [SRC_ARRAY]
    movzx ecx, byte ptr [SID_PTR+1]
    lea edx, [INDEX*4+8]
    cmp dword ptr [SP+PTR_BYTES], edx
    jb Lsid_short
    sub dword ptr [SP+PTR_BYTES], edx
    mov eax, [SRC_ARRAY+PTR_BYTES]
    mov [DST_ARRAY], AREA
    mov [DST_ARRAY+PTR_BYTES], eax
    mov ecx, edx
    mov ACC, AREA
    sub ACC, SID_PTR
    cmp ACC, INDEX
    jb Lsid_overlap
    rep movsb
    jmp Lsid_advance
Lsid_overlap:
    // 目的地在來源範圍內，倒序複製以保留重疊資料，不改變方向旗標。
    dec ecx
    mov al, [SID_PTR+INDEX]
    mov [AREA+INDEX], al
    test ecx, ecx
    jnz Lsid_overlap
    mov ecx, edx
    add AREA, INDEX
Lsid_advance:
    add SRC_ARRAY, 2*PTR_BYTES
    add DST_ARRAY, 2*PTR_BYTES
    dec dword ptr [SP]
    jnz Lsid_next
Lsid_done:
#ifdef __x86_64__
    mov ACC, [SP+96]
    mov INDEX, [SP+104]
#else
    mov ACC, [SP+48]
    mov INDEX, [SP+52]
#endif
    mov [ACC], AREA
    mov edx, [SP+PTR_BYTES]
    mov [INDEX], edx
    xor eax, eax
    jmp Lsid_return
Lsid_short:
    mov eax, 0xc0000023
Lsid_return:
    add SP, 2*PTR_BYTES
    pop AREA
    pop SID_PTR
    pop DST_ARRAY
    pop SRC_ARRAY
#ifdef __x86_64__
    ret
#else
    ret 28
#endif
end RtlCopySidAndAttributesArray
#undef SRC_ARRAY
#undef DST_ARRAY
#undef SID_PTR
#undef AREA
#undef SP
#undef INDEX
#undef ACC
#undef PTR_BYTES
