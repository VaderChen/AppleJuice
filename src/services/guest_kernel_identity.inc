#include "kernel_identity_layout.h"
#ifdef __x86_64__
#define KI_PTR rax
#define KI_RET(n) ret
#define KI_CURRENT mov rax, qword ptr gs:[KI_TEB64_THREAD]
#define KI_ARG mov rax, rcx
#define KI_REQUESTOR mov rax, [rax+KI_IRP64_THREAD]
#else
#define KI_PTR eax
#define KI_RET(n) ret n
#define KI_CURRENT mov eax, dword ptr fs:[KI_TEB32_THREAD]
#define KI_ARG mov eax, [esp+4]
#define KI_REQUESTOR mov eax, [eax+KI_IRP32_THREAD]
#endif

.macro kernel_current name, owner, word
entry \name
    KI_CURRENT
    test KI_PTR, KI_PTR
    jz 1f
.if \owner
    mov KI_PTR, [KI_PTR+KI_OWNER]
.endif
.if \word
    mov eax, [KI_PTR+\word]
.endif
    ret
1:  slow_end \name
.endm

kernel_current KeGetCurrentThread, 0, 0
kernel_current IoGetCurrentProcess, 1, 0
kernel_current PsGetCurrentThreadId, 0, KI_ID
kernel_current PsGetCurrentProcessId, 1, KI_ID
kernel_current PsGetCurrentProcessSessionId, 1, KI_SESSION

.macro kernel_field name, kind, offset
entry \name
    KI_ARG
.ifc \kind,OwnerWord
    mov KI_PTR, [KI_PTR+KI_OWNER]
    mov eax, [KI_PTR+\offset]
.endif
.ifc \kind,Address
    add KI_PTR, \offset
.endif
.ifc \kind,Word
    mov eax, [KI_PTR+\offset]
.endif
.ifc \kind,Pointer
    mov KI_PTR, [KI_PTR+\offset]
.endif
.ifc \kind,Quad
#ifndef __x86_64__
    mov edx, [eax+\offset+4]
#endif
    mov KI_PTR, [KI_PTR+\offset]
.endif
    KI_RET(4)
end \name
.endm
#define KI_FIELD(name, kind, offset) kernel_field name, kind, offset
#include "kernel_identity_fields.inc"
#undef KI_FIELD

.macro kernel_requestor name, field
entry \name
    KI_ARG
    KI_REQUESTOR
    test KI_PTR, KI_PTR
    jz 1f
    mov KI_PTR, [KI_PTR+KI_OWNER]
.if \field
    mov eax, [KI_PTR+\field]
.endif
1:  KI_RET(4)
end \name
.endm
kernel_requestor IoGetRequestorProcess, 0
kernel_requestor IoGetRequestorProcessId, KI_ID

entry IoGetRequestorSessionId
    KI_ARG
    KI_REQUESTOR
    test KI_PTR, KI_PTR
    jz 1f
    mov KI_PTR, [KI_PTR+KI_OWNER]
    mov ecx, [KI_PTR+KI_SESSION]
    xor eax, eax
    jmp 2f
1:  mov ecx, -1
    mov eax, 0xc0000001
2:
#ifdef __x86_64__
    mov [rdx], ecx
#else
    mov edx, [esp+8]
    mov [edx], ecx
#endif
    KI_RET(8)
end IoGetRequestorSessionId
