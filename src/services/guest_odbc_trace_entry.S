/* 一般呼叫直接尾跳。啟用追蹤時記錄真正的公開入口，維持呼叫者的參數與堆疊。 */
#ifdef __x86_64__
.text
.seh_proc aj_trace_dispatch
aj_trace_dispatch:
    subq $88,%rsp
    .seh_stackalloc 88
    .seh_endprologue
    movq %r11,32(%rsp)
    movq %rcx,40(%rsp)
    movq %rdx,48(%rsp)
    movq %r8,56(%rsp)
    movq %r9,64(%rsp)
    movq %r10,%rcx
    call aj_trace_call
    movq 32(%rsp),%r11
    movq 40(%rsp),%rcx
    movq 48(%rsp),%rdx
    movq 56(%rsp),%r8
    movq 64(%rsp),%r9
    addq $88,%rsp
    jmp *%r11
.seh_endproc
#endif
.macro odbc_entry name,bytes
.section .rdata,"dr"
.Lname\@:
    .asciz "\name"
.text
#ifdef __x86_64__
.globl entry_\name
entry_\name:
    cmpl $0,aj_trace_enabled(%rip)
    je .Ldirect\@
    leaq .Lname\@(%rip),%r10
    leaq aj_\name(%rip),%r11
    jmp aj_trace_dispatch
.Ldirect\@:
    jmp aj_\name
#else
.globl _entry_\name\()@\bytes
_entry_\name\()@\bytes:
    cmpl $0,_aj_trace_enabled
    je .Ldirect\@
    pushl $.Lname\@
    call _aj_trace_call
    addl $4,%esp
.Ldirect\@:
    jmp _aj_\name\()@\bytes
#endif
.endm
#define ODBC_API(name,bytes,ordinal) odbc_entry name,bytes
