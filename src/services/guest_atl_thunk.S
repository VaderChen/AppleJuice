// 組譯一次的 WNDPROC 跳板，只在建立程式頁時填入各自的客體資料位址。
#ifdef __i386__
#define SYM(name) _##name
#else
#define SYM(name) name
#endif
.section .rdata,"dr"
.globl SYM(atl_stub_start), SYM(atl_stub_pointer), SYM(atl_stub_end)
SYM(atl_stub_start):
#ifdef __i386__
    .byte 0xb8             // mov eax, imm32
SYM(atl_stub_pointer):
    .long 0
    movl 4(%eax), %ecx
    movl %ecx, 4(%esp)
    jmp *(%eax)
#else
    .byte 0x48,0xb8        // mov rax, imm64
SYM(atl_stub_pointer):
    .quad 0
    movq 8(%rax), %rcx
    jmp *(%rax)
#endif
SYM(atl_stub_end):
.if (SYM(atl_stub_end) - SYM(atl_stub_start)) > 16
.error "WNDPROC 入口超出槽位"
.endif
