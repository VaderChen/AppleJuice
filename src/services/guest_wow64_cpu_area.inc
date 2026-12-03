#include "wow64_cpu_area_layout.h"
// r10 為 CPU 保留區。成功時 r11 是 CONTEXT、rax 是延伸指標槽、ecx 是架構旗標、edx 是旗標偏移。
.macro wow_layout
    movzx eax, word ptr [r10+2]
#define WOW_CASE(machine,alignment,length,offset,flags) cmp eax,machine ; jne 1f ; lea r11,[r10+4+alignment-1] ; and r11,-alignment ; lea rax,[r11+length+7] ; and rax,-8 ; mov ecx,flags ; mov edx,offset ; jmp 2f ; 1:
    WOW_CPU_LAYOUTS(WOW_CASE)
#undef WOW_CASE
    mov eax,0xc000000d
    ret
2:
.endm

entry RtlWow64GetCpuAreaInfo
    mov r10,rcx
    wow_layout
    mov [r8],r11
    mov [r8+8],rax
    add r11,rdx
    mov [r8+16],r11
    mov [r8+24],r10
    mov [r8+32],ecx
    mov dx,[r10+2]
    mov [r8+36],dx
    add rax,8
    mov [r8+40],rax
    xor eax,eax
    ret
end RtlWow64GetCpuAreaInfo

entry RtlWow64GetCurrentCpuArea
    mov r9,rcx
    mov [rsp+8],rdx
    mov r10,qword ptr gs:[X64ARM_TLS_X64_INLINE_OFFSET+8*WOW_CPU_AREA_TLS_SLOT]
    wow_layout
    test r9,r9
    jz 3f
    mov dx,[r10+2]
    mov [r9],dx
3:  mov rdx,[rsp+8]
    test rdx,rdx
    jz 4f
    mov [rdx],r11
4:  test r8,r8
    jz 5f
    mov rax,[rax]
    mov [r8],rax
5:  xor eax,eax
    ret
end RtlWow64GetCurrentCpuArea
