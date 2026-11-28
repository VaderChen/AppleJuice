// SE_RM_CONTROL_VALID 屬於兩種描述元共用的表頭；NT 與 Win32 只在回傳契約上不同。
#ifdef __x86_64__
#define SD rcx
#define VALUE rdx
#define RM_RETURN ret
#else
#define SD ecx
#define VALUE edx
#define RM_RETURN ret 8
#endif
.macro rm_arguments
#ifndef __x86_64__
    mov SD, [esp+4]
    mov VALUE, [esp+8]
#endif
.endm

.macro rm_get name, native
entry \name
    rm_arguments
    xor eax, eax
    test byte ptr [SD+3], 0x40
    jz 1f
    mov al, [SD+1]
    mov [VALUE], al
    mov eax, \native
    RM_RETURN
1:
    mov [VALUE], al
.if !\native
    mov eax, 13
.endif
    RM_RETURN
end \name
.endm

.macro rm_set name
entry \name
    rm_arguments
    test VALUE, VALUE
    jz 1f
    or word ptr [SD+2], 0x4000
    mov al, [VALUE]
    jmp 2f
1:
    and word ptr [SD+2], 0xbfff
    xor eax, eax
2:
    mov [SD+1], al
    xor eax, eax
    RM_RETURN
end \name
.endm

rm_get GetSecurityDescriptorRMControl, 0
rm_get RtlGetSecurityDescriptorRMControl, 1
rm_set SetSecurityDescriptorRMControl
rm_set RtlSetSecurityDescriptorRMControl
#undef SD
#undef VALUE
#undef RM_RETURN
