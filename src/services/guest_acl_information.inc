// 同一個成功路徑用於 Win32 與 NT。錯誤交回服務以分別設定 LastError 或傳回原始 NTSTATUS。
.macro acl_set_revision name, success
entry \name
#ifdef __x86_64__
#define ACL_PTR rcx
#define INFO_PTR rdx
#define ACL_TMP rax
#define ACL_SP rsp
    cmp r9d, 1
    jne 2f
    cmp r8d, 4
    jb 2f
#else
#define ACL_PTR ecx
#define INFO_PTR edx
#define ACL_TMP eax
#define ACL_SP esp
    cmp dword ptr [esp+16], 1
    jne 2f
    cmp dword ptr [esp+12], 4
    jb 2f
    mov ecx, [esp+4]
    mov edx, [esp+8]
#endif
.if \success
    // Win32 會檢查整份 ACL，並把記憶體錯誤轉為 LastError。只在已知可寫的呼叫堆疊頁直接處理空 ACL。
    mov ACL_TMP, ACL_PTR
    xor ACL_TMP, ACL_SP
    shr ACL_TMP, 12
    jne 2f
    mov ACL_TMP, INFO_PTR
    xor ACL_TMP, ACL_SP
    shr ACL_TMP, 12
    jne 2f
    test dl, 3
    jne 2f
    mov eax, ecx
    and eax, 4095
    cmp eax, 4088
    ja 2f
    cmp word ptr [ACL_PTR+4], 0
    jne 2f
    movzx eax, word ptr [ACL_PTR+2]
    cmp eax, 8
    jb 2f
    test al, 3
    jne 2f
    lea eax, [ACL_PTR+ACL_TMP-1]
    xor eax, ecx
    shr eax, 12
    jne 2f
    cmp dword ptr [INFO_PTR], 4
    ja 2f
.endif
    movzx eax, byte ptr [ACL_PTR]
    cmp eax, 2
    jb 2f
    cmp eax, 4
    ja 2f
#ifdef __x86_64__
    mov r10d, [rdx]
    cmp r10d, eax
    jb 2f
    mov [rcx], r10b
    mov eax, \success
    ret
#else
    mov edx, [edx]
    cmp edx, eax
    jb 2f
    mov [ecx], dl
    mov eax, \success
    ret 16
#endif
2:  slow_end \name
.endm

acl_set_revision RtlSetInformationAcl, 0
acl_set_revision SetAclInformation, 1
#undef ACL_PTR
#undef INFO_PTR
#undef ACL_TMP
#undef ACL_SP
