/* 客體使用沒有 Pentium 除法缺陷的 x87 實作。在客體暫存器堆疊上直接運算，
   保留 80 位元運算元、控制字、狀態、例外與呼叫點的清理約定。 */
.intel_syntax noprefix
.text
.macro entry name
    .section .drectve
    .ascii " -export:\name"
    .text
    .globl _\name
_\name:
.endm
.macro memory name,op,width,bytes
    entry \name
    \op \width ptr [esp+4]
    ret \bytes
.endm
.macro unary name,op
    entry \name
    \op
    ret
.endm
#define X87_MEMORY(name,op,width,bytes) memory name,op,width,bytes
#define X87_LEAF(name,op) unary name,op
#define X87_REGISTER(name) entry name
#include "crt_x87_operations.inc"
#undef X87_MEMORY
#undef X87_LEAF
#undef X87_REGISTER

// EAX 的第 3～5 位選擇 ST(i)，第 0～2 位選擇方向、目的及是否彈出。
    and eax,63
    jmp dword ptr [.Ltable+eax*4]

.macro forms i
    .section .rdata,"dr"
    .long .Lto_top\i,.Linvalid,.Lreverse_top\i,.Linvalid
    .long .Lto_reg\i,.Lpop_reg\i,.Lreverse_reg\i,.Lreverse_pop\i
    .text
.Lto_top\i:       fdiv   st(0),st(\i)
                 ret
.Lreverse_top\i:  fdivr  st(0),st(\i)
                 ret
.Lto_reg\i:       fdiv   st(\i),st(0)
                 ret
.Lpop_reg\i:      fdivp  st(\i),st(0)
                 ret
.Lreverse_reg\i:  fdivr  st(\i),st(0)
                 ret
.Lreverse_pop\i:  fdivrp st(\i),st(0)
                 ret
.endm
.section .rdata,"dr"
.p2align 2
.Ltable:
.irp i,0,1,2,3,4,5,6,7
    forms \i
.endr
.Linvalid:
    int 6
