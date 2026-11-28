/* NLG 匯出是偵錯器觀察例外跳轉的位置。Win32 的兩個入口在常式
   內部，必須保留進入該位置時的堆疊與暫存器。每版 CRT 有自己的位置。 */
#ifdef __i386__
#define CNAME(x) _##x
#else
#define CNAME(x) x
#endif
.macro exported label
.globl CNAME(\label)
CNAME(\label):
.section .drectve
.ascii " -export:\label"
.text
.endm

.macro nlg prefix
.text
.p2align 4
#ifdef __i386__
/* 進入時 EAX 為目標、EBP 為父框架，堆疊上的參數為原因碼。 */
.Lnotify\prefix:
    pushl %ebx
    pushl %ecx
    movl $.Ldestination\prefix,%ebx
    movl 12(%esp),%ecx
    movl %ecx,8(%ebx)
    movl %eax,4(%ebx)
    movl %ebp,12(%ebx)
    pushl %ebp
    pushl %ecx
    pushl %eax
    jmp *.Lsites\prefix
exported \prefix\()NlgDispatch2
    popl %eax
    popl %ecx
    popl %ebp
    popl %ecx
    popl %ebx
    ret $4

/* Win32 呼叫 catch funclet。父框架、回傳目的地與原因碼跨呼叫保留。
   傳入 (funclet, parent, code)，Return 的客體標籤就是間接呼叫的返回位址。 */
exported \prefix\()NlgCall
    pushl %ebp
    movl %esp,%ebp
    subl $4,%esp
    pushl %ebx
    pushl %ecx
    movl 8(%ebp),%eax
    movl 12(%ebp),%ebx
    movl 16(%ebp),%ecx
    pushl %ebp
    movl %ebx,%ebp
    pushl %ecx
    call .Lnotify\prefix
    pushl %esi
    pushl %edi
    pushl .Lsites\prefix+4
    jmp *%eax
exported \prefix\()NlgReturn
    popl %edi
    popl %esi
    movl %ebp,%ebx
    popl %ebp
    movl 16(%ebp),%ecx
    pushl %ebp
    movl %ebx,%ebp
    cmpl $0x100,%ecx
    jne .Lreport\prefix
    movl $2,%ecx
.Lreport\prefix:
    pushl %ecx
    call .Lnotify\prefix
    popl %ebp
    popl %ecx
    popl %ebx
    leave
    ret $12

/* 無參數的 Win32 展開 funclet 沿用派送器提供的 EBP。 */
exported \prefix\()NlgUnwind
    movl 4(%esp),%eax
    pushl $0x101
    call .Lnotify\prefix
    cmpl $0,8(%esp)
    je .Lfinally\prefix
    movl $1,%ecx
.Lfinally\prefix:
    pushl .Lsites\prefix+8
    jmp *%eax
exported \prefix\()NlgReturn2
    ret

.section .drectve
.ascii " -export:\prefix\()NlgSites,data"
.data
.p2align 2
.globl _\prefix\()NlgSites
_\prefix\()NlgSites:
.Lsites\prefix:
    .long _\prefix\()NlgDispatch2,_\prefix\()NlgReturn,_\prefix\()NlgReturn2
.Ldestination\prefix:
    .long 0x19930520,0,0,0
.endm
#else
/* Win64 將目標、原因及父框架發布在 home space，R9 帶識別碼。
   兩個公開標記分開保有客體 PC，執行到該處可直接單步返回。 */
.globl \prefix\()NlgNotify
\prefix\()NlgNotify:
.Lnotify\prefix:
    movq %rcx,8(%rsp)
    movl %r8d,16(%rsp)
    movq %rdx,24(%rsp)
    movl $0x19930520,%r9d
    jmp *.Lsites\prefix(%rip)
exported \prefix\()NlgDispatch2
    ret
.p2align 4
exported \prefix\()NlgReturn2
    ret
.p2align 4
.seh_proc \prefix\()NlgCall
exported \prefix\()NlgCall
    subq $72,%rsp
    .seh_stackalloc 72
    .seh_endprologue
    movq %rcx,32(%rsp)      /* 函式位址 */
    movq %rdx,40(%rsp)      /* 父框架 */
    movq %r9,48(%rsp)       /* funclet 的第一個參數 */
    .ifc \prefix,frameFh4
    movl %r8d,56(%rsp)
    .endif
    movq %rcx,%rax
    call .Lnotify\prefix
    movq 48(%rsp),%rcx
    call *%rax
    call *.Lsites\prefix+8(%rip)
    movq %rax,%rcx
    .ifc \prefix,frameFh4
    /* FH4 catch 以索引選擇兩個 continuation 之一。通知使用程式位址；
       RAX 保留原值，宿主以同一份 metadata 驗證並恢復執行。 */
    cmpl $0x100,56(%rsp)
    jne .Lexitnotify\prefix
    cmpq $2,%rcx
    jae .Lexitnotify\prefix
    movq 112(%rsp,%rcx,8),%rcx
    testq %rcx,%rcx
    jz .Ldone\prefix
.Lexitnotify\prefix:
    .endif
    movq 40(%rsp),%rdx
    movl $2,%r8d
    call .Lnotify\prefix
.Ldone\prefix:
    addq $72,%rsp
    ret
.seh_endproc
.section .drectve
.ascii " -export:\prefix\()NlgSites,data"
.data
.p2align 3
.globl \prefix\()NlgSites
\prefix\()NlgSites:
.Lsites\prefix:
    .quad \prefix\()NlgDispatch2,\prefix\()NlgReturn2
.endm
#endif

nlg frame0
nlg frame1
nlg frame2
nlg frame3
nlg frame4
nlg frame5

#ifndef __i386__
nlg frameFh4
#endif
