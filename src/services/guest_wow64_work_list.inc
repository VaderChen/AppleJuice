// RCX 為客體共用區的清單頭。低 DWORD 是相對偏移與 flush 位元，高 DWORD 是修改次數。
// cmpxchg 一次發布兩個欄位；失敗時 RAX 直接提供下一次嘗試的起點。
.macro wow_publish next
    mov r11,rax
    shr r11,32
    inc r11d
    shl r11,32
    or r11,\next
    lock cmpxchg qword ptr [rcx],r11
.endm

.macro wow_push name,work
entry \name
    .if \work
    mov qword ptr [r8],0
    .endif
    mov r8d,edx
    sub r8d,ecx
    mov rax,[rcx]
1:  mov [rdx],eax
    mov r9d,r8d
    .if \work
    mov r10d,eax
    and r10d,0x80000000
    or r9d,r10d
    .endif
    wow_publish r9
    jne 1b
    mov eax,1
    ret
end \name
.endm

wow_push RtlWow64PushCrossProcessWorkOntoFreeList,0
wow_push RtlWow64PushCrossProcessWorkOntoWorkList,1

entry RtlWow64PopCrossProcessWorkFromFreeList
    mov rax,[rcx]
1:  test eax,eax
    jz 2f
    mov r10d,eax
    and r10d,0x7fffffff
    add r10,rcx
    mov r9d,[r10]
    wow_publish r9
    jne 1b
    mov dword ptr [r10],0
    mov rax,r10
    ret
2:  xor eax,eax
    ret
end RtlWow64PopCrossProcessWorkFromFreeList

entry RtlWow64RequestCrossProcessHeavyFlush
    mov rax,[rcx]
1:  mov r9d,eax
    or r9d,0x80000000
    wow_publish r9
    jne 1b
    mov eax,1
    ret
end RtlWow64RequestCrossProcessHeavyFlush

entry RtlWow64PopAllCrossProcessWorkFromWorkList
    xor r9d,r9d
    mov rax,[rcx]
1:  test eax,eax
    jz 2f
    wow_publish r9
    jne 1b
2:  mov r8d,eax
    shr r8d,31
    mov [rdx],r8b
    // 已取走整串節點，反轉為提交順序。只有旗標的偏移代表串尾。
    and eax,0x7fffffff
    jz 4f
3:  mov r11d,eax
    and r11d,0x7fffffff
    mov r10d,[rcx+r11]
    mov [rcx+r11],r9d
    mov r9d,eax
    mov eax,r10d
    test eax,0x7fffffff
    jnz 3b
    lea rax,[rcx+r11]
4:  ret
end RtlWow64PopAllCrossProcessWorkFromWorkList
