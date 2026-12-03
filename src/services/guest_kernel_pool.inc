// 小區塊的尾端表頭保存容量與配額位元，整頁配置沿用一頁且無配額標記的查詢契約。
entry ExQueryPoolBlockSize
#ifndef __x86_64__
    mov ecx, [esp+4]
    mov edx, [esp+8]
#endif
    test ecx, 4095
    jz 1f
#ifdef __x86_64__
    mov eax, [rcx-4]
#else
    mov eax, [ecx-4]
#endif
    mov ecx, eax
    shr ecx, 31
    and eax, 0x7fffffff
    jmp 2f
1:  mov eax, 4096
    xor ecx, ecx
2:
#ifdef __x86_64__
    mov [rdx], cl
    ret
#else
    mov [edx], cl
    ret 8
#endif
end ExQueryPoolBlockSize
