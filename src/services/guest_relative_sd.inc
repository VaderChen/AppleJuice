// 呼叫者提供的描述元若落在同一頁，可直接轉換。跨頁與無效輸入由共用服務檢查。
// 暫存四個有效位移後才搬移，保留重疊的元件與未使用的 ACL 空間。
#ifdef __x86_64__
#define SD_ACC rax
#define SD_INDEX rcx
#define SD_DELTA rdx
#define SD_BASE rbp
#define SD_PART rbx
#define SD_SRC rsi
#define SD_DST rdi
#define SD_SP rsp
#define SD_UNIT 8
#else
#define SD_ACC eax
#define SD_INDEX ecx
#define SD_DELTA edx
#define SD_BASE ebp
#define SD_PART ebx
#define SD_SRC esi
#define SD_DST edi
#define SD_SP esp
#define SD_UNIT 4
#endif

.macro sd_entry name, success
entry \name
#ifdef __x86_64__
    mov rax, rcx
#else
    mov eax, [esp+4]
    mov edx, [esp+8]
#endif
    call Lsd_try_in_place
    test eax, eax
    jnz 1f
    mov eax, \success
#ifdef __x86_64__
    ret
#else
    ret 8
#endif
1:  slow_end \name
.endm

// 兩種公開 ABI 與共用本體位於同一個程式片段，可保留區段內相對呼叫。
.alt_entry _guest_RtlSelfRelativeToAbsoluteSD2_end
.alt_entry _guest_MakeAbsoluteSD2
.alt_entry _guest_MakeAbsoluteSD2_end
sd_entry RtlSelfRelativeToAbsoluteSD2, 0
sd_entry MakeAbsoluteSD2, 1

Lsd_try_in_place:
    push SD_BASE
    push SD_PART
    push SD_SRC
    push SD_DST
    push SD_INDEX
    push SD_DELTA
    sub SD_SP, 32
    mov SD_BASE, SD_ACC
    test SD_BASE, SD_BASE
    jz Lsd_slow
    test SD_DELTA, SD_DELTA
    jz Lsd_slow
    // [0..15] 為四個元件位移；[16,20,24] 為最小位移、末端、頁內剩餘長度。
    and eax, 4095
    mov ecx, 4096
    sub ecx, eax
    cmp ecx, 5*SD_UNIT
    jb Lsd_slow
    mov [SD_SP+24], ecx
    cmp byte ptr [SD_BASE], 1
    jne Lsd_slow
    test word ptr [SD_BASE+2], 0x8000
    jz Lsd_slow
    mov dword ptr [SD_SP+16], -1
    mov dword ptr [SD_SP+20], 0
    xor ecx, ecx
Lsd_field:
    mov eax, [SD_BASE+4+SD_INDEX*4]
    cmp ecx, 2
    jb Lsd_keep
    jne Lsd_dacl
    test byte ptr [SD_BASE+2], 16
    jmp Lsd_present
Lsd_dacl:
    test byte ptr [SD_BASE+2], 4
Lsd_present:
    jnz Lsd_keep
    xor eax, eax
Lsd_keep:
    mov [SD_SP+SD_INDEX*4],eax
    test eax, eax
    jz Lsd_next
    test eax, 3
    jnz Lsd_slow
    cmp eax, 20
    jb Lsd_slow
    mov edx, [SD_SP+24]
    sub edx, 8
    cmp eax, edx
    ja Lsd_slow
    lea SD_PART, [SD_BASE+SD_ACC]
    cmp ecx, 2
    jae Lsd_acl
    cmp byte ptr [SD_PART], 1
    jne Lsd_slow
    movzx edx, byte ptr [SD_PART+1]
    cmp edx, 15
    ja Lsd_slow
    lea edx, [SD_DELTA*4+8]
    jmp Lsd_extent
Lsd_acl:
    // 帶 ACE 的 ACL 交給檢查每個 ACE 邊界的既有 ACL parser。
    cmp word ptr [SD_PART+4], 0
    jne Lsd_slow
    cmp byte ptr [SD_PART], 2
    je Lsd_acl_size
    cmp byte ptr [SD_PART], 4
    jne Lsd_slow
Lsd_acl_size:
    movzx edx, word ptr [SD_PART+2]
    cmp edx, 8
    jb Lsd_slow
    test edx, 3
    jnz Lsd_slow
Lsd_extent:
    add edx, eax
    cmp edx, [SD_SP+24]
    ja Lsd_slow
    cmp eax, [SD_SP+16]
    jae Lsd_end
    mov [SD_SP+16], eax
Lsd_end:
    cmp edx, [SD_SP+20]
    jbe Lsd_next
    mov [SD_SP+20], edx
Lsd_next:
    inc ecx
    cmp ecx, 4
    jb Lsd_field
#ifdef __x86_64__
    mov ecx, [rsp+20]
    test ecx, ecx
    jz Lsd_room
    sub ecx, [rsp+16]
Lsd_room:
    lea eax, [rcx+40]
    cmp eax, [rsp+24]
    ja Lsd_slow
    mov rdx, [rsp+32]
    cmp [rdx], eax
    jb Lsd_slow
    test ecx, ecx
    jz Lsd_install
    mov esi, [rsp+16]
    add rsi, rbp
    lea rdi, [rbp+40]
    cmp rsi, rdi
    je Lsd_install
    ja Lsd_forward
    // 目的在來源後方，倒序搬移而不變更方向旗標。
Lsd_reverse:
    dec ecx
    mov al, [rsi+rcx]
    mov [rdi+rcx], al
    test ecx, ecx
    jnz Lsd_reverse
    jmp Lsd_install
Lsd_forward:
    rep movsb
#endif
Lsd_install:
    xor ecx, ecx
Lsd_pointer:
    mov eax, [SD_SP+SD_INDEX*4]
    test eax, eax
    jz Lsd_store
#ifdef __x86_64__
    sub eax, [rsp+16]
    add eax, 40
#endif
    add SD_ACC, SD_BASE
Lsd_store:
    mov [SD_BASE+SD_UNIT+SD_INDEX*SD_UNIT], SD_ACC
    inc ecx
    cmp ecx, 4
    jb Lsd_pointer
    and word ptr [SD_BASE+2], 0x7fff
    xor eax, eax
    jmp Lsd_done
Lsd_slow:
    mov eax, 1
Lsd_done:
    add SD_SP, 32
    pop SD_DELTA
    pop SD_INDEX
    pop SD_DST
    pop SD_SRC
    pop SD_PART
    pop SD_BASE
    ret
#undef SD_ACC
#undef SD_INDEX
#undef SD_DELTA
#undef SD_BASE
#undef SD_PART
#undef SD_SRC
#undef SD_DST
#undef SD_SP
#undef SD_UNIT
