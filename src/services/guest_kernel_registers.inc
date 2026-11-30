// MMIO 存取寬度與暫存器型別相同，每一個元素恰好讀寫一次；包含跨呼叫的完整記憶體屏障。
#ifdef __x86_64__
#define REG_PTR rcx
#define BUF_PTR rdx
#define COUNT r8d
#else
#define REG_PTR ecx
#define BUF_PTR edx
#define COUNT ebx
#endif

.macro register_api name, size, acc, input, width, writing, buffer
entry \name
#ifndef __x86_64__
    mov ecx,[esp+4]
    .if (\writing || \buffer)
        mov edx,[esp+8]
    .endif
#endif
    .if \buffer
#ifndef __x86_64__
        push ebx
        mov ebx,[esp+16]
#endif
        test COUNT,COUNT
        jz 2f
1:
        .if \writing
            mov \acc,\size ptr [BUF_PTR]
            mov \size ptr [REG_PTR],\acc
        .else
            mov \acc,\size ptr [REG_PTR]
            mov \size ptr [BUF_PTR],\acc
        .endif
        add REG_PTR,\width
        add BUF_PTR,\width
        dec COUNT
        jnz 1b
2:
#ifndef __x86_64__
        pop ebx
#endif
    .else
        .if \writing
            mov \size ptr [REG_PTR],\input
        .else
            .if \width < 4
                movzx eax,\size ptr [REG_PTR]
            .else
                mov \acc,\size ptr [REG_PTR]
            .endif
        .endif
    .endif
    mfence
#ifdef __x86_64__
    ret
#else
    .if \buffer
        ret 12
    .elseif \writing
        ret 8
    .else
        ret 4
    .endif
#endif
end \name
.endm

.macro register_width type, size, acc, input, width
register_api READ_REGISTER_\type,\size,\acc,\input,\width,0,0
register_api WRITE_REGISTER_\type,\size,\acc,\input,\width,1,0
register_api READ_REGISTER_BUFFER_\type,\size,\acc,\input,\width,0,1
register_api WRITE_REGISTER_BUFFER_\type,\size,\acc,\input,\width,1,1
.endm
register_width UCHAR,byte,al,dl,1
register_width USHORT,word,ax,dx,2
register_width ULONG,dword,eax,edx,4
#ifdef __x86_64__
register_width ULONG64,qword,rax,rdx,8
#endif
#undef REG_PTR
#undef BUF_PTR
#undef COUNT
