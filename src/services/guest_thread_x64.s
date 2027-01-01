// Windows x64 執行緒區域常式。資料始終讀寫目前 GS 指向的 TEB，不快取執行緒值。
// 只使用 volatile 暫存器；除另有註明的純量與型別比較常式外不變更 XMM，不變更非 volatile GPR 或 RSP（RET 除外）。
// TLS 的 64 個內建槽與 1024 個擴充槽沿用 WindowsServices 的既有配置。
#include "guest_tls_layout.h"
#include "srw_held_layout.h"
#include "guest_crt_state.h"
#include "crt_time_limits.h"
#include "guest_once_layout.h"
#include "gdi_batch_layout.h"
#include "d3d12_root_binding_layout.h"
#include "d3d12_descriptor_layout.h"
#include "d3d12_object_layout.h"
#include "vulkan_descriptor_ring_layout.h"
.intel_syntax noprefix
.text
.macro entry name
.p2align 5
.globl _guest_\name
_guest_\name:
.endm
.macro end name
.globl _guest_\name\()_end
_guest_\name\()_end:
.endm

entry GetLastError
    mov eax, dword ptr gs:[X64ARM_TLS_X64_ERROR_OFFSET]
    ret
end GetLastError

entry SetLastError
    mov dword ptr gs:[X64ARM_TLS_X64_ERROR_OFFSET], ecx
    xor eax, eax
    ret
end SetLastError

.macro tls_read name, clear_error
entry \name
    // DWORD 參數：不使用呼叫者未定義的 RCX 高半部。
    mov ecx, ecx
    cmp ecx, X64ARM_TLS_SLOTS
    jae Linvalid\@
    cmp ecx, X64ARM_TLS_INLINE_SLOTS
    jae Lexpanded\@
    mov rax, qword ptr gs:[rcx*8+X64ARM_TLS_X64_INLINE_OFFSET]
    jmp Lvalue\@
Lexpanded\@:
    // 0x2000 + (index - 64) * 8；與 C provider 的實際配置相同。
    mov rax, qword ptr gs:[rcx*8+X64ARM_TLS_EXPANSION_OFFSET-X64ARM_TLS_INLINE_SLOTS*8]
Lvalue\@:
.if \clear_error
    mov dword ptr gs:[X64ARM_TLS_X64_ERROR_OFFSET], 0
.endif
    ret
Linvalid\@:
.if \clear_error
    mov dword ptr gs:[X64ARM_TLS_X64_ERROR_OFFSET], 87
.endif
    xor eax, eax
    ret
end \name
.endm
tls_read TlsGetValue, 1
tls_read TlsGetValue2, 0

entry GetCurrentProcess
    mov rax, -1
    ret
end GetCurrentProcess
entry GetCurrentThread
    mov rax, -2
    ret
end GetCurrentThread

entry GetCurrentThreadId
    // TEB ClientId.UniqueThread：主執行緒與建立執行緒的 public_id 均由服務層寫入 gs:[0x48]。
    mov eax, dword ptr gs:[0x48]
    ret
end GetCurrentThreadId

// 成功保持 LastError；DWORD 索引截斷，LPVOID 保留完整 64 位元。
// 低 64 槽採最小驗證，擴充槽讀程序共用配置位元圖；只使用 volatile GPR。
entry TlsSetValue
    mov ecx, ecx
    cmp ecx, X64ARM_TLS_INLINE_SLOTS
    jb Lset_small
    cmp ecx, X64ARM_TLS_SLOTS
    jae Lset_invalid
    mov eax, ecx
    shr eax, 6
    .byte 0x49, 0xb8 // mov r8, imm64；初始化時填入配置位元圖位址。
Ltls_bitmap_patch:
    .quad 0
    mov r8, qword ptr [r8+rax*8]
    bt r8, rcx
    jnc Lset_invalid
    mov qword ptr gs:[rcx*8+X64ARM_TLS_EXPANSION_OFFSET-X64ARM_TLS_INLINE_SLOTS*8], rdx
    jmp Lset_success
Lset_small:
    mov qword ptr gs:[rcx*8+X64ARM_TLS_X64_INLINE_OFFSET], rdx
Lset_success:
    mov eax, 1
    ret
Lset_invalid:
    mov dword ptr gs:[X64ARM_TLS_X64_ERROR_OFFSET], 87
    xor eax, eax
    ret
end TlsSetValue
.set _guest_tls_bitmap_patch, Ltls_bitmap_patch - _guest_TlsSetValue

// SRW 鎖字組編碼（與服務層共用，見 srw_word.hpp）：bit0 獨占持有、bit1 宿主有等待者、bit2 起為共用持有數。
// 獨占持有者記在自己的 TEB 私有頁（srw_held_layout.h），供宿主對持有者做優先權繼承。
// 快速路徑只在 bit0／bit1 皆零時以 lock cmpxchg（JIT 對應 LSE CASAL）取得或釋放；其餘狀態尾跳原服務，
// 由宿主處理競爭、等待與喚醒。只使用 RAX／RDX 與旗標，RCX 保持原值供慢路徑。
.macro slow_end name
    jmp qword ptr [rip + Lslot_\name]
.p2align 3
Lslot_\name:
    .quad 0
end \name
.endm

// 只有 provider 已發布、物件字組也相符的已完成結果可直接返回。
// 初始化、回呼、等待、重試及重新使用物件的狀態轉移仍走原服務。
// volatile 暫存器保留 RCX/RDX/R8/R9，任何 miss 都能用原參數尾跳。
.macro once_completed name, begin
entry \name
.if \begin
    test edx, -2
    jne 9f
    test r8b, 3
    jne 9f
.endif
    test cl, 7
    jne 9f
    test r9b, 7
    jne 9f
    mov rax, rcx
    shr rax, 3
    // 折疊高位，避免不同配置區中相同低位偏移的物件持續互相逐出。
    mov r11, rax
    shr r11, X64ARM_ONCE_CACHE_BITS
    xor rax, r11
    and eax, X64ARM_ONCE_CACHE_COUNT-1
    shl eax, 4
    .byte 0x49, 0xbb // mov r11, imm64；沿既有頁位址修補，不保留外部重定位。
Lonce_patch\@:
    .quad 0
.set _guest_\name\()_once_cache_patch, Lonce_patch\@ - _guest_\name
    mov r11, qword ptr [r11+X64ARM_ONCE_CACHE_POINTER_OFFSET]
    cmp r11, 1
    jbe 9f
    add r11, rax
    cmp qword ptr [r11], rcx
    jne 9f
    mov r10, qword ptr [r11+8]
    cmp qword ptr [r11], rcx
    jne 9f
    // 同值 CAS 同時核對物件世代與可寫性；不以純讀省略 provider 的 Write 契約。
    mov rax, r10
    lock cmpxchg qword ptr [rcx], r10
    jne 9f
.if \begin
    // 先驗證全部輸出再提交，失敗 CAS 也不改變原值。
    xor eax, eax
    lock cmpxchg dword ptr [r8], eax
.endif
    test r9, r9
    je 1f
    xor eax, eax
    lock cmpxchg qword ptr [r9], rax
1:
.if \begin
    mov dword ptr [r8], 0
.endif
    test r9, r9
    je 2f
    and r10, -4
    mov qword ptr [r9], r10
2:
    mov eax, 1
    ret
9:
slow_end \name
.endm
once_completed InitOnceBeginInitialize, 1
once_completed InitOnceExecuteOnce, 0

entry AcquireSRWLockExclusive
    xor eax, eax
    mov edx, 1
    lock cmpxchg qword ptr [rcx], rdx
    jne 1f
    mov eax, ecx
    and eax, X64ARM_SRW_HELD_X64_MASK
    mov qword ptr gs:[rax + X64ARM_SRW_HELD_X64_OFFSET], rcx
    ret
1:
slow_end AcquireSRWLockExclusive

entry ReleaseSRWLockExclusive
    mov edx, ecx
    and edx, X64ARM_SRW_HELD_X64_MASK
    cmp qword ptr gs:[rdx + X64ARM_SRW_HELD_X64_OFFSET], rcx
    jne 2f
    mov qword ptr gs:[rdx + X64ARM_SRW_HELD_X64_OFFSET], 0
2:
    mov eax, 1
    xor edx, edx
    lock cmpxchg qword ptr [rcx], rdx
    jne 1f
    ret
1:
slow_end ReleaseSRWLockExclusive

entry AcquireSRWLockShared
    mov rax, qword ptr [rcx]
    test al, 3
    jne 1f
    cmp rax, -4
    je 1f
    lea rdx, [rax + 4]
    lock cmpxchg qword ptr [rcx], rdx
    jne 1f
    ret
1:
slow_end AcquireSRWLockShared

entry ReleaseSRWLockShared
    mov rax, qword ptr [rcx]
    test al, 3
    jne 1f
    cmp rax, 4
    jb 1f
    lea rdx, [rax - 4]
    lock cmpxchg qword ptr [rcx], rdx
    jne 1f
    ret
1:
slow_end ReleaseSRWLockShared

entry TryAcquireSRWLockExclusive
    xor eax, eax
    mov edx, 1
    lock cmpxchg qword ptr [rcx], rdx
    jne 1f
    mov eax, ecx
    and eax, X64ARM_SRW_HELD_X64_MASK
    mov qword ptr gs:[rax + X64ARM_SRW_HELD_X64_OFFSET], rcx
    mov eax, 1
    ret
1:
slow_end TryAcquireSRWLockExclusive

entry TryAcquireSRWLockShared
    mov rax, qword ptr [rcx]
    test al, 3
    jne 1f
    cmp rax, -4
    je 1f
    lea rdx, [rax + 4]
    lock cmpxchg qword ptr [rcx], rdx
    jne 1f
    mov eax, 1
    ret
1:
slow_end TryAcquireSRWLockShared
// 臨界區段（字組協定與服務層共用，見 windows_threads.cpp）：LockCount＝-1 未持有；持有時低 30 位元為遞迴次數−1、
// bit30 表示宿主有等待者；0x7fffffff 為未持有但有等待者。OwningThread 為 TEB ClientId.UniqueThread（gs:[0x48]）。
// 取得：未持有（-1）時 CAS 成 0；未持有但有等待者（0x7fffffff）時與 Windows（Vista 以後）的不公平臨界區段相同直接搶得，
// CAS 成 0x40000000 保留等待者位元（服務層 critical_acquire 同一協定，被喚醒的等待者發現已被取得就繼續等）。
// 遞迴由持有者遞增／遞減；有等待者的完全釋放、loader lock（PEB+0x800）、遞迴上限與非持有者解鎖以原參數尾跳原服務。
// 只使用 RAX／RDX 與旗標（多處理器自旋另用 R8），RCX 保持原值。
.macro critical_loader_lock
    mov rax, qword ptr gs:[0x60]
    add rax, 0x800
    cmp rcx, rax
    je 1f
.endm

entry EnterCriticalSection
    critical_loader_lock
    mov eax, -1
    xor edx, edx
    lock cmpxchg dword ptr [rcx + 8], edx
    jne 2f
5:
    mov eax, dword ptr gs:[0x48]
    mov qword ptr [rcx + 16], rax
    mov dword ptr [rcx + 12], 1
    ret
2:
    // 未持有但有等待者：搶得並保留等待者位元（不公平鎖，避免每次交接都經宿主喚醒形成鎖護送）。
    cmp eax, 0x7fffffff
    jne 7f
    mov edx, 0x40000000
    lock cmpxchg dword ptr [rcx + 8], edx
    je 5b
7:
    mov edx, dword ptr gs:[0x48]
    cmp qword ptr [rcx + 16], rdx
    jne 3f
    mov edx, dword ptr [rcx + 12]
    cmp edx, 0x3ffffffe
    jae 1f
    inc edx
    mov dword ptr [rcx + 12], edx
    lock inc dword ptr [rcx + 8]
    ret
3:
    // 他人持有：多處理器（PEB NumberOfProcessors>1）時先有界自旋等字組回到未持有（-1，或有等待者的 0x7fffffff），
    // 逾量才進原服務登記等待；單處理器直接進服務。自旋期間不設等待位元。
    mov rdx, qword ptr gs:[0x60]
    cmp dword ptr [rdx + 0xb8], 1
    jbe 1f
    mov r8d, 4000
4:
    pause
    mov eax, dword ptr [rcx + 8]
    cmp eax, -1
    je 8f
    cmp eax, 0x7fffffff
    jne 6f
    mov edx, 0x40000000
    lock cmpxchg dword ptr [rcx + 8], edx
    je 5b
    jmp 6f
8:
    xor edx, edx
    lock cmpxchg dword ptr [rcx + 8], edx
    je 5b
6:
    dec r8d
    jne 4b
1:
slow_end EnterCriticalSection

entry LeaveCriticalSection
    critical_loader_lock
    mov eax, dword ptr gs:[0x48]
    cmp qword ptr [rcx + 16], rax
    jne 1f
    mov edx, dword ptr [rcx + 12]
    cmp edx, 1
    jne 2f
    // 先清除擁有者再釋放字組：新持有者寫入的擁有者不會被覆寫。
    mov qword ptr [rcx + 16], 0
    mov dword ptr [rcx + 12], 0
    xor eax, eax
    mov edx, -1
    lock cmpxchg dword ptr [rcx + 8], edx
    jne 3f
    ret
3:
    // 有等待者：恢復擁有權，由原服務釋放並喚醒。
    mov eax, dword ptr gs:[0x48]
    mov qword ptr [rcx + 16], rax
    mov dword ptr [rcx + 12], 1
    jmp 1f
2:
    jb 1f
    dec edx
    mov dword ptr [rcx + 12], edx
    lock dec dword ptr [rcx + 8]
    ret
1:
slow_end LeaveCriticalSection

entry TryEnterCriticalSection
    critical_loader_lock
    mov eax, -1
    xor edx, edx
    lock cmpxchg dword ptr [rcx + 8], edx
    jne 2f
    mov eax, dword ptr gs:[0x48]
    mov qword ptr [rcx + 16], rax
    mov dword ptr [rcx + 12], 1
    mov eax, 1
    ret
2:
    // 未持有但有等待者：與 EnterCriticalSection 相同直接搶得並保留等待者位元。
    cmp eax, 0x7fffffff
    jne 7f
    mov edx, 0x40000000
    lock cmpxchg dword ptr [rcx + 8], edx
    jne 4f
    mov eax, dword ptr gs:[0x48]
    mov qword ptr [rcx + 16], rax
    mov dword ptr [rcx + 12], 1
    mov eax, 1
    ret
7:
    mov edx, dword ptr gs:[0x48]
    cmp qword ptr [rcx + 16], rdx
    jne 4f
    mov edx, dword ptr [rcx + 12]
    cmp edx, 0x3ffffffe
    jae 1f
    inc edx
    mov dword ptr [rcx + 12], edx
    lock inc dword ptr [rcx + 8]
    mov eax, 1
    ret
4:
    // 由其他執行緒持有：與 Windows 相同直接回 FALSE，不進服務。
    xor eax, eax
    ret
1:
slow_end TryEnterCriticalSection
// FLS：服務層在 TEB+0x1840 維護目前執行緒（或其目前 fiber）的 128 個值，+0x400 為程序共用的使用中位元圖，
// 並以 TEB FlsData（gs:[0x17c8]）指向該區。所有寫入（Alloc／Free／SetValue、fiber 切換、執行緒結束）都由
// 服務層同步，常式只讀。未使用的索引與服務層相同：回 0，FlsGetValue 另設 LastError 87；指標為零時尾跳原服務。
.macro fls_read name, set_error
entry \name
    mov ecx, ecx
    mov rax, qword ptr gs:[0x17c8]
    test rax, rax
    je 1f
    cmp ecx, 128
    jae 2f
    mov edx, ecx
    shr edx, 6
    mov rdx, qword ptr [rax + rdx*8 + 0x400]
    bt rdx, rcx
    jnc 2f
    mov rax, qword ptr [rax + rcx*8]
.if \set_error
    mov dword ptr gs:[X64ARM_TLS_X64_ERROR_OFFSET], 0
.endif
    ret
2:
.if \set_error
    mov dword ptr gs:[X64ARM_TLS_X64_ERROR_OFFSET], 87
.endif
    xor eax, eax
    ret
1:
slow_end \name
.endm
fls_read FlsGetValue, 1
fls_read FlsGetValue2, 0
// SList（x64 SLIST_HEADER：低 64 位元 Depth:16／Sequence:48，高 64 位元 16 位元組對齊的第一項指標｜低 4 位元保留旗標），
// 與服務層 slist::（windows_slist.hpp）格式相同。每次更新序號加一並以 LOCK CMPXCHG16B 一次比較交換整個標頭（防 ABA），
// worker 上直接完成，不經協調者。CMPXCHG16B 以 RCX:RBX 為新值：RBX 暫存於 R11，不動堆疊。
entry InitializeSListHead
    mov qword ptr [rcx], 0
    mov qword ptr [rcx + 8], 0
    ret
end InitializeSListHead
entry QueryDepthSList
    movzx eax, word ptr [rcx]
    ret
end QueryDepthSList
// 回傳原本的第一項；entry->Next 每次重試都改寫成目前的第一項。
entry InterlockedPushEntrySList
    mov r10, rcx
    mov r9, rdx
    mov r11, rbx
    mov rax, qword ptr [r10]
    mov rdx, qword ptr [r10 + 8]
1:
    mov r8, rdx
    and r8, -16
    mov qword ptr [r9], r8
    lea rbx, [rax + 0x10000]
    and rbx, -65536
    lea ecx, [rax + 1]
    movzx ecx, cx
    or rbx, rcx
    mov rcx, rdx
    and ecx, 15
    or rcx, r9
    lock cmpxchg16b xmmword ptr [r10]
    jne 1b
    mov rbx, r11
    mov rax, r8
    ret
end InterlockedPushEntrySList
// 空串列回 NULL（不改標頭）。
entry InterlockedPopEntrySList
    mov r10, rcx
    mov r11, rbx
    mov rax, qword ptr [r10]
    mov rdx, qword ptr [r10 + 8]
1:
    mov r8, rdx
    and r8, -16
    je 2f
    mov r9, qword ptr [r8]
    lea rbx, [rax + 0x10000]
    and rbx, -65536
    lea ecx, [rax - 1]
    movzx ecx, cx
    or rbx, rcx
    mov rcx, rdx
    and ecx, 15
    or rcx, r9
    lock cmpxchg16b xmmword ptr [r10]
    jne 1b
    mov rbx, r11
    mov rax, r8
    ret
2:
    mov rbx, r11
    xor eax, eax
    ret
end InterlockedPopEntrySList
// 取走整串：回傳原本的第一項，深度歸零；已空時回 NULL。
entry InterlockedFlushSList
    mov r10, rcx
    mov r11, rbx
    mov rax, qword ptr [r10]
    mov rdx, qword ptr [r10 + 8]
1:
    mov r8, rdx
    and r8, -16
    je 2f
    lea rbx, [rax + 0x10000]
    and rbx, -65536
    mov rcx, rdx
    and ecx, 15
    lock cmpxchg16b xmmword ptr [r10]
    jne 1b
2:
    mov rbx, r11
    mov rax, r8
    ret
end InterlockedFlushSList
// D3D12 ID3D12Resource::GetGPUVirtualAddress：橋接物件 [this+8] 保存緩衝的 GPU 虛擬位址（紋理為 0），建立時寫入、
// 物件存續期間不變（見 windows_d3d12.cpp 的 make_resource）。直接返回，不經服務、不離開原生碼。
entry D3D12ResourceGetGPUVirtualAddress
    mov rax, qword ptr [rcx + 8]
    ret
end D3D12ResourceGetGPUVirtualAddress
// ID3D12DescriptorHeap::GetCPU／GPUDescriptorHandleForHeapStart（MSVC ABI：結構經 RDX 隱藏指標返回，RAX=RDX）：
// 橋接物件 [this+8]／[this+16] 保存建立時配置的 CPU／GPU 起點（非 shader-visible 堆積 GPU 為 0），存續期間不變。
entry D3D12HeapGetCPUDescriptorHandleForHeapStart
    mov rax, qword ptr [rcx + 8]
    mov qword ptr [rdx], rax
    mov rax, rdx
    ret
end D3D12HeapGetCPUDescriptorHandleForHeapStart
entry D3D12HeapGetGPUDescriptorHandleForHeapStart
    mov rax, qword ptr [rcx + 16]
    mov qword ptr [rdx], rax
    mov rax, rdx
    ret
end D3D12HeapGetGPUDescriptorHandleForHeapStart
// D3D11／D3D10／DXGI 橋接物件的 COM AddRef／Release：介面物件 [this+8] 指向該物件身分共用的 32 位元引用計數格
// （見 windows_d3d11.cpp 的 reference_count）。AddRef 只做原子加一並回傳新值；Release 在計數大於 1 時以 CAS 減一，
// 否則（最後一次或計數異常）尾跳 vtable 前一格保存的同家族 Release 服務，由服務在圖形鎖下銷毀或回報錯誤。
entry ComBridgeAddRef
    mov rdx, qword ptr [rcx + 8]
    mov eax, 1
    lock xadd dword ptr [rdx], eax
    inc eax
    ret
end ComBridgeAddRef
entry ComBridgeRelease
    mov rdx, qword ptr [rcx + 8]
    mov eax, dword ptr [rdx]
1:
    cmp eax, 1
    ja 2f
    mov rax, qword ptr [rcx]
    jmp qword ptr [rax - 8]
2:
    lea r8d, [rax - 1]
    lock cmpxchg dword ptr [rdx], r8d
    jne 1b
    mov eax, r8d
    ret
end ComBridgeRelease
// LONG 固定為 32 位元；Pointer 使用完整 64 位元。LOCK／隱含鎖定 XCHG
// 共用既有原子指令的完整記憶體順序、故障及執行緒中斷契約。
.macro interlocked_word name, operation
entry \name
    test cl, 3
    jne 1f
    .ifc \operation,increment
    mov eax, 1
    lock xadd dword ptr [rcx], eax
    inc eax
    .endif
    .ifc \operation,decrement
    mov eax, -1
    lock xadd dword ptr [rcx], eax
    dec eax
    .endif
    .ifc \operation,add
    mov eax, edx
    lock xadd dword ptr [rcx], eax
    .endif
    .ifc \operation,exchange
    mov eax, edx
    xchg dword ptr [rcx], eax
    .endif
    .ifc \operation,compare
    mov eax, r8d
    lock cmpxchg dword ptr [rcx], edx
    .endif
    ret
1:
slow_end \name
.endm
interlocked_word InterlockedExchange, exchange
interlocked_word InterlockedIncrement, increment
interlocked_word InterlockedDecrement, decrement
interlocked_word InterlockedExchangeAdd, add
interlocked_word InterlockedCompareExchange, compare

entry InterlockedExchangePointer
    test cl, 7
    jne 1f
    mov rax, rdx
    xchg qword ptr [rcx], rax
    ret
1:
slow_end InterlockedExchangePointer

entry InterlockedCompareExchangePointer
    test cl, 7
    jne 1f
    mov rax, r8
    lock cmpxchg qword ptr [rcx], rdx
    ret
1:
slow_end InterlockedCompareExchangePointer

// __chkstk（kernel32／ntdll）：函式序言以任意 8 位元組對齊呼叫，不能進入要求 RSP 為 16n+8 的主機服務。
// RAX 為要配置的位元組數；自呼叫端堆疊（RSP+8）所在頁往下逐頁讀取到目標所在頁，未映射範圍照常故障。
// 與 MSVC 相同只使用 R10／R11 並保留 RAX；配置大小超過堆疊位址時不探測（由之後的 SUB RSP 自行故障）。
entry __chkstk
    lea r10, [rsp+8]
    mov r11, r10
    sub r11, rax
    jb 2f
    and r10, -4096
1:
    cmp r10, r11
    jbe 2f
    sub r10, 4096
    test byte ptr [r10], 0
    jmp 1b
2:
    ret
end __chkstk
// 本程序版本直接讀目前 TEB／PEB 與 PE 標頭；遠端 PID、損毀標頭由宿主完整流程承接。
entry GetProcessVersion
    test ecx, ecx
    jz 1f
    cmp ecx, dword ptr gs:[0x40]
    jne 9f
1:
    mov rdx, qword ptr gs:[0x60]
    mov rdx, qword ptr [rdx+0x10]
    cmp word ptr [rdx], 0x5a4d
    jne 9f
    mov eax, dword ptr [rdx+60]
    cmp eax, -77
    ja 9f
    add rdx, rax
    cmp dword ptr [rdx], 0x4550
    jne 9f
    cmp word ptr [rdx+24], 0x20b
    jne 9f
    movzx eax, word ptr [rdx+72]
    shl eax, 16
    movzx edx, word ptr [rdx+74]
    or eax, edx
    ret
9:
slow_end GetProcessVersion
// 共用 EH／fiber 邊界發布的目前計數；僅使用 volatile RAX 與旗標。
entry CxxUncaughtCount
    mov eax, dword ptr gs:[X64ARM_CXX_X64_UNCAUGHT_OFFSET]
    ret
end CxxUncaughtCount
entry CxxUncaughtAny
    mov eax, dword ptr gs:[X64ARM_CXX_X64_UNCAUGHT_OFFSET]
    test eax, eax
    setne al
    movzx eax, al
    ret
end CxxUncaughtAny
// 與 x86／宿主查詢相同，讀取 Win64 PEB 的 CurrentDirectory，無宿主呼叫。
entry CrtGetDrive
    mov rcx, qword ptr gs:[0x60]
    mov rcx, qword ptr [rcx+0x20]
    test rcx, rcx
    jz 1f
    cmp word ptr [rcx+0x38], 4
    jb 1f
    mov rdx, qword ptr [rcx+0x40]
    test rdx, rdx
    jz 1f
    test byte ptr [rcx+8], 1
    jnz 2f
    add rdx, rcx
2:
    cmp word ptr [rdx+2], 58
    jne 1f
    movzx eax, word ptr [rdx]
    or eax, 32
    sub eax, 97
    cmp eax, 25
    ja 1f
    inc eax
    ret
1:
    xor eax, eax
    ret
end CrtGetDrive

// Winsock 純數值轉換；保留 LastError，無指標存取或宿主服務。
entry WinsockSwap16
    mov eax, ecx
    rol ax, 8
    movzx eax, ax
    ret
end WinsockSwap16
entry WinsockSwap32
    mov eax, ecx
    bswap eax
    ret
end WinsockSwap32

// 不可變 NLS 目錄的群組位元圖由同一份宿主資料修補，查詢不離開常駐執行。
entry IsValidLanguageGroup
    sub ecx, 1
    cmp ecx, 16
    ja 1f
    sub edx, 1
    cmp edx, 1
    ja 1f
    .byte 0xb8 // mov eax, imm32
Llanguage_groups_patch:
    .long 0
    bt eax, ecx
    setc al
    movzx eax, al
    ret
1:
    xor eax, eax
    ret
end IsValidLanguageGroup
.set _guest_language_groups_patch, Llanguage_groups_patch - _guest_IsValidLanguageGroup
.macro gui_timing name, offset, setter
entry \name
    .byte 0x48,0xb8 // movabs rax, 客體時序指標槽
Lgui_timing_\name:
    .quad 0
    mov rax, qword ptr [rax]
.if \setter
.if \offset == 0
    mov edx, 500
    test ecx, ecx
    cmovz ecx, edx
    mov edx, 5000
    cmp ecx, edx
    cmova ecx, edx
.endif
    mov dword ptr [rax+\offset], ecx
    mov eax, 1
.else
    mov eax, dword ptr [rax+\offset]
.endif
    ret
end \name
.globl _guest_\name\()_gui_timing_patch
.set _guest_\name\()_gui_timing_patch, Lgui_timing_\name - _guest_\name
.endm
gui_timing GetDoubleClickTime, 0, 0
gui_timing GetCaretBlinkTime, 4, 0
gui_timing SetDoubleClickTime, 0, 1
gui_timing SetCaretBlinkTime, 4, 1
// 空批次直接讀寫目前 TEB；有待發布的像素則保留 ABI 尾跳共用 GDI provider。
entry GdiFlush
    cmp dword ptr gs:[X64ARM_GDI_BATCH_X64_OFFSET+X64ARM_GDI_BATCH_PENDING_OFFSET], 0
    jne 1f
    mov eax, 1
    ret
1:
slow_end GdiFlush

entry GdiGetBatchLimit
    cmp dword ptr gs:[X64ARM_GDI_BATCH_X64_OFFSET+X64ARM_GDI_BATCH_PENDING_OFFSET], 0
    jne 1f
    mov eax, dword ptr gs:[X64ARM_GDI_BATCH_X64_OFFSET]
    mov edx, X64ARM_GDI_BATCH_DEFAULT
    test eax, eax
    cmovz eax, edx
    ret
1:
slow_end GdiGetBatchLimit

entry GdiSetBatchLimit
    cmp dword ptr gs:[X64ARM_GDI_BATCH_X64_OFFSET+X64ARM_GDI_BATCH_PENDING_OFFSET], 0
    jne 1f
    mov eax, dword ptr gs:[X64ARM_GDI_BATCH_X64_OFFSET]
    mov edx, X64ARM_GDI_BATCH_DEFAULT
    test eax, eax
    cmovz eax, edx
    test ecx, ecx
    cmovz ecx, edx
    mov dword ptr gs:[X64ARM_GDI_BATCH_X64_OFFSET], ecx
    ret
1:
slow_end GdiSetBatchLimit

// D3D12 根描述元及描述元表：清單由應用程式同步錄製。在清單自己的客體緩衝內依序追加，
// 確認有空間後才寫入，最後更新筆數。緩衝滿、停用或已關閉時，保留參數尾跳原服務。
.macro d3d12_root_binding name, opcode
entry \name
    mov r10, qword ptr [rcx + X64ARM_D3D12_LIST_ROOT_BUFFER]
    test r10, r10
    je 1f
    mov eax, dword ptr [r10]
    cmp eax, X64ARM_D3D12_ROOT_BUFFER_CAPACITY
    jae 1f
    lea r11d, [rax + 1]
    shl eax, X64ARM_D3D12_ROOT_BINDING_SHIFT
    mov dword ptr [r10 + rax + X64ARM_D3D12_ROOT_BUFFER_HEADER], \opcode
    mov dword ptr [r10 + rax + X64ARM_D3D12_ROOT_BUFFER_HEADER + 4], edx
    mov qword ptr [r10 + rax + X64ARM_D3D12_ROOT_BUFFER_HEADER + 8], r8
    mov dword ptr [r10], r11d
    xor eax, eax
    ret
1:
slow_end \name
.endm
#define D3D12_ROOT_ENTRY(method, opcode) d3d12_root_binding D3D12List##method, opcode ;
X64ARM_D3D12_ROOT_BINDING_METHODS(D3D12_ROOT_ENTRY)
#undef D3D12_ROOT_ENTRY

// 直接繪製與根描述元共用清單緩衝。堆疊跨頁或不符合一般呼叫框架時交回宿主核對。
.macro d3d12_draw name, opcode, indexed
entry \name
    mov eax, esp
    and eax, 4095
    cmp eax, 4096 - 48 - 8 * \indexed
    ja 1f
    and eax, 15
    cmp eax, 8
    jne 1f
    mov r10, qword ptr [rcx + X64ARM_D3D12_LIST_ROOT_BUFFER]
    test r10, r10
    je 1f
    mov eax, dword ptr [r10]
    cmp eax, X64ARM_D3D12_ROOT_BUFFER_CAPACITY - 2
    ja 1f
    mov r11d, eax
    shl r11, X64ARM_D3D12_ROOT_BINDING_SHIFT
    add r11, r10
    mov rax, qword ptr [rsp + 40]
.if \indexed
    mov rcx, qword ptr [rsp + 48]
.endif
    mov dword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER], \opcode
    mov dword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 4], edx
    mov dword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 8], r8d
    mov dword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 12], r9d
    mov dword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 16], eax
.if \indexed
    mov dword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 20], ecx
.endif
    mov eax, dword ptr [r10]
    lea eax, [rax + 2]
    mov dword ptr [r10], eax
    xor eax, eax
    ret
1:
slow_end \name
.endm
d3d12_draw D3D12ListDrawInstanced, X64ARM_D3D12_DRAW_INSTANCED, 0
d3d12_draw D3D12ListDrawIndexedInstanced, X64ARM_D3D12_DRAW_INDEXED_INSTANCED, 1

// 將檢視值在呼叫當下複製到清單。多筆、空檢視及滿緩衝仍交回完整錄製。
.macro d3d12_input name, opcode, view, vertex
entry \name
.if \vertex
    cmp r8d, 1
    jne 1f
.endif
    test \view, \view
    je 1f
    mov r10, qword ptr [rcx + X64ARM_D3D12_LIST_ROOT_BUFFER]
    test r10, r10
    je 1f
    mov eax, dword ptr [r10]
    cmp eax, X64ARM_D3D12_ROOT_BUFFER_CAPACITY - 2
    ja 1f
    mov r11d, eax
    shl r11, X64ARM_D3D12_ROOT_BINDING_SHIFT
    add r11, r10
    mov rax, qword ptr [\view]
    mov rcx, qword ptr [\view + 8]
    mov dword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER], \opcode
.if \vertex
    mov dword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 4], edx
.endif
    mov qword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 8], rax
    mov qword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 16], rcx
    mov eax, dword ptr [r10]
    lea eax, [rax + 2]
    mov dword ptr [r10], eax
    xor eax, eax
    ret
1:
slow_end \name
.endm

// 第二頁（Win64 一律映射於獨立位址，與第一頁不相鄰：常式不可跨過這個頁界，直接跳躍也不可跨頁；windows_services.cpp 於編譯期核對）。
// 保留 Win64 呼叫框架，慢路徑仍能讀到原始參數。
.p2align 12, 0xcc
d3d12_input D3D12ListIASetIndexBuffer, X64ARM_D3D12_IA_INDEX_BUFFER, rdx, 0

// IASetVertexBuffers(StartSlot, NumViews, pViews)：1～16 筆檢視拆成逐槽的單一檢視紀錄（宿主重播逐槽設定，
// 與一次設定連續 N 槽等價）。先核對筆數、起始槽 < 32、清單緩衝夠放 2N 槽，之後才改暫存器；紀錄全部寫完
// 才發布計數，讀檢視失敗時沒有可見的部分結果。NumViews 與 StartSlot 只用低 32 位元。空檢視、0 筆或超過
// 16 筆、超界起始槽及滿緩衝仍交回完整錄製。
entry D3D12ListIASetVertexBuffers
    lea eax, [r8 - 1]
    cmp eax, 15
    ja 1f
    cmp edx, 32
    jae 1f
    test r9, r9
    je 1f
    mov r10, qword ptr [rcx + X64ARM_D3D12_LIST_ROOT_BUFFER]
    test r10, r10
    je 1f
    mov r11d, dword ptr [r10]
    lea eax, [r11 + 2 * r8]
    cmp eax, X64ARM_D3D12_ROOT_BUFFER_CAPACITY
    ja 1f
    mov r8d, r8d
2:
    mov eax, r11d
    shl rax, X64ARM_D3D12_ROOT_BINDING_SHIFT
    add rax, r10
    mov rcx, qword ptr [r9]
    mov dword ptr [rax + X64ARM_D3D12_ROOT_BUFFER_HEADER], X64ARM_D3D12_IA_VERTEX_BUFFER
    mov dword ptr [rax + X64ARM_D3D12_ROOT_BUFFER_HEADER + 4], edx
    mov qword ptr [rax + X64ARM_D3D12_ROOT_BUFFER_HEADER + 8], rcx
    mov rcx, qword ptr [r9 + 8]
    mov qword ptr [rax + X64ARM_D3D12_ROOT_BUFFER_HEADER + 16], rcx
    add r9, 16
    inc edx
    add r11d, 2
    dec r8d
    jnz 2b
    mov dword ptr [r10], r11d
    xor eax, eax
    ret
1:
slow_end D3D12ListIASetVertexBuffers

// 清單狀態、根簽章、根常數與派送：同樣在呼叫當下把參數值寫入清單緩衝，完成後才更新筆數。
.macro d3d12_value name, opcode
entry \name
    mov r10, qword ptr [rcx + X64ARM_D3D12_LIST_ROOT_BUFFER]
    test r10, r10
    je 1f
    mov eax, dword ptr [r10]
    cmp eax, X64ARM_D3D12_ROOT_BUFFER_CAPACITY
    jae 1f
    lea r11d, [rax + 1]
    shl eax, X64ARM_D3D12_ROOT_BINDING_SHIFT
    mov dword ptr [r10 + rax + X64ARM_D3D12_ROOT_BUFFER_HEADER], \opcode
    mov qword ptr [r10 + rax + X64ARM_D3D12_ROOT_BUFFER_HEADER + 8], rdx
    mov dword ptr [r10], r11d
    xor eax, eax
    ret
1:
slow_end \name
.endm
#define D3D12_VALUE_ENTRY(method, opcode) d3d12_value D3D12List##method, opcode ;
X64ARM_D3D12_VALUE_METHODS(D3D12_VALUE_ENTRY)
#undef D3D12_VALUE_ENTRY

.macro d3d12_triple name, opcode
entry \name
    mov r10, qword ptr [rcx + X64ARM_D3D12_LIST_ROOT_BUFFER]
    test r10, r10
    je 1f
    mov eax, dword ptr [r10]
    cmp eax, X64ARM_D3D12_ROOT_BUFFER_CAPACITY
    jae 1f
    lea r11d, [rax + 1]
    shl eax, X64ARM_D3D12_ROOT_BINDING_SHIFT
    mov dword ptr [r10 + rax + X64ARM_D3D12_ROOT_BUFFER_HEADER], \opcode
    mov dword ptr [r10 + rax + X64ARM_D3D12_ROOT_BUFFER_HEADER + 4], edx
    mov dword ptr [r10 + rax + X64ARM_D3D12_ROOT_BUFFER_HEADER + 8], r8d
    mov dword ptr [r10 + rax + X64ARM_D3D12_ROOT_BUFFER_HEADER + 12], r9d
    mov dword ptr [r10], r11d
    xor eax, eax
    ret
1:
slow_end \name
.endm
#define D3D12_TRIPLE_ENTRY(method, opcode) d3d12_triple D3D12List##method, opcode ;
X64ARM_D3D12_TRIPLE_METHODS(D3D12_TRIPLE_ENTRY)
#undef D3D12_TRIPLE_ENTRY

// RSSetViewports(Num, p)：單一視埠直接複製。0 筆、多筆或空指標交回完整錄製。
entry D3D12ListRSSetViewports
    cmp edx, 1
    jne 1f
    test r8, r8
    je 1f
    mov r10, qword ptr [rcx + X64ARM_D3D12_LIST_ROOT_BUFFER]
    test r10, r10
    je 1f
    mov eax, dword ptr [r10]
    cmp eax, X64ARM_D3D12_ROOT_BUFFER_CAPACITY - 2
    ja 1f
    mov r11d, eax
    shl r11, X64ARM_D3D12_ROOT_BINDING_SHIFT
    add r11, r10
    mov r9, qword ptr [r8]
    mov rdx, qword ptr [r8 + 8]
    mov rcx, qword ptr [r8 + 16]
    mov dword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER], X64ARM_D3D12_RS_VIEWPORT
    mov qword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 8], r9
    mov qword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 16], rdx
    mov qword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 24], rcx
    add eax, 2
    mov dword ptr [r10], eax
    xor eax, eax
    ret
1:
slow_end D3D12ListRSSetViewports

// RSSetScissorRects(Num, p)：1～16 個矩形，內容從首槽的 value 起連續存放，共占 Num+1 槽。
entry D3D12ListRSSetScissorRects
    lea eax, [rdx - 1]
    cmp eax, X64ARM_D3D12_SCISSOR_LIMIT - 1
    ja 1f
    test r8, r8
    je 1f
    mov r10, qword ptr [rcx + X64ARM_D3D12_LIST_ROOT_BUFFER]
    test r10, r10
    je 1f
    mov r11d, dword ptr [r10]
    lea eax, [r11 + rdx + 1]
    cmp eax, X64ARM_D3D12_ROOT_BUFFER_CAPACITY
    ja 1f
    shl r11, X64ARM_D3D12_ROOT_BINDING_SHIFT
    add r11, r10
    mov dword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER], X64ARM_D3D12_RS_SCISSOR
    mov dword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 4], edx
    shl edx, 4
2:
    sub edx, 16
    mov rcx, qword ptr [r8 + rdx]
    mov r9, qword ptr [r8 + rdx + 8]
    mov qword ptr [r11 + rdx + X64ARM_D3D12_ROOT_BUFFER_HEADER + 8], rcx
    mov qword ptr [r11 + rdx + X64ARM_D3D12_ROOT_BUFFER_HEADER + 16], r9
    jnz 2b
    mov dword ptr [r10], eax
    xor eax, eax
    ret
1:
slow_end D3D12ListRSSetScissorRects

// Set*Root32BitConstants(參數, 數量, 來源, 目的位移)：只讀來源的 4×數量位元組，由後往前複製。
// 數量為 0 或超過上限、空來源及剩餘槽數不足時，未改寫任何參數暫存器即交回完整錄製。
.macro d3d12_constants name, opcode
entry \name
    lea eax, [r8 - 1]
    cmp eax, X64ARM_D3D12_ROOT_CONSTANTS_LIMIT - 1
    ja 1f
    test r9, r9
    je 1f
    mov r10, qword ptr [rcx + X64ARM_D3D12_LIST_ROOT_BUFFER]
    test r10, r10
    je 1f
    // 首槽加 ceil(數量/4) 個資料槽。
    shr eax, 2
    add eax, 2
    mov r11d, dword ptr [r10]
    add eax, r11d
    cmp eax, X64ARM_D3D12_ROOT_BUFFER_CAPACITY
    ja 1f
    shl r11, X64ARM_D3D12_ROOT_BINDING_SHIFT
    add r11, r10
    mov dword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER], \opcode
    mov dword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 4], edx
    mov dword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 8], r8d
    mov edx, dword ptr [rsp + 40]
    mov dword ptr [r11 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 12], edx
    mov r8d, r8d
    test r8b, 1
    je 2f
    dec r8d
    mov edx, dword ptr [r9 + r8 * 4]
    mov qword ptr [r11 + r8 * 4 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 16], rdx
    test r8d, r8d
    je 3f
2:
    mov rdx, qword ptr [r9 + r8 * 4 - 8]
    mov qword ptr [r11 + r8 * 4 + X64ARM_D3D12_ROOT_BUFFER_HEADER + 8], rdx
    sub r8d, 2
    jne 2b
3:
    mov dword ptr [r10], eax
    xor eax, eax
    ret
1:
slow_end \name
.endm
#define D3D12_CONSTANTS_ENTRY(method, opcode) d3d12_constants D3D12List##method, opcode ;
X64ARM_D3D12_CONSTANTS_METHODS(D3D12_CONSTANTS_ENTRY)
#undef D3D12_CONSTANTS_ENTRY

// BeginEvent／EndEvent／SetMarker：重播端不使用事件內容，沒有回傳值，也不改變清單狀態。
entry D3D12ListEvent
    xor eax, eax
    ret
end D3D12ListEvent

.macro descriptor_offset handle, low, slow
    mov rax, \handle
    sub rax, r11
    cmp rax, X64ARM_D3D12_DESCRIPTOR_ARENA_HANDLES
    jae \slow
    test \low, X64ARM_D3D12_DESCRIPTOR_STRIDE - 1
    jnz \slow
    shr rax, X64ARM_D3D12_DESCRIPTOR_WORD_SHIFT
.endm

entry D3D12DeviceCreateConstantBufferView
    test rcx, rcx
    jz 1f
    test rdx, rdx
    jz 1f
    mov r10, qword ptr [rcx + X64ARM_D3D12_DESCRIPTOR_DEVICE_ARENA]
    test r10, r10
    jz 1f
    movabs r11, X64ARM_D3D12_DESCRIPTOR_ARENA_HANDLE
    descriptor_offset r8, r8b, 1f
    add r10, rax
    mov rax, qword ptr [r10]
    test rax, rax
    jz 1f
    mov r9d, edx
    and r9d, 4095
    cmp r9d, 4084
    ja 1f
    mov r11, qword ptr [rdx]
    test r11, r11
    js 1f
    test r11b, r11b
    jnz 1f
    mov r9d, dword ptr [rdx + 8]
    sub r9d, 256
    cmp r9d, 65280
    ja 1f
    test r9b, r9b
    jnz 1f
    shr r9d, 8
    or r11, r9
    bts r11, 63
    lock cmpxchg qword ptr [r10], r11
    jne 1f
    xor eax, eax
    ret
1:
slow_end D3D12DeviceCreateConstantBufferView

entry D3D12DeviceCopyDescriptorsSimple
    test rcx, rcx
    jz 1f
    cmp edx, 1
    jne 1f
    mov r10, qword ptr [rcx + X64ARM_D3D12_DESCRIPTOR_DEVICE_ARENA]
    test r10, r10
    jz 1f
    movabs r11, X64ARM_D3D12_DESCRIPTOR_ARENA_HANDLE
    descriptor_offset r8, r8b, 1f
    add r10, rax
    descriptor_offset r9, r9b, 1f
    mov r11, qword ptr [rcx + X64ARM_D3D12_DESCRIPTOR_DEVICE_ARENA]
    mov r11, qword ptr [r11 + rax]
    test r11, r11
    jz 1f
    mov rax, qword ptr [r10]
    test rax, rax
    jz 1f
    lock cmpxchg qword ptr [r10], r11
    jne 1f
    xor eax, eax
    ret
1:
slow_end D3D12DeviceCopyDescriptorsSimple

.macro copy_nx name, unit
entry \name
    mov rax, rcx
    test rax, rax
    jz 4f
    test rdx, rdx
    jz 4f
    test r8d, r8d
    jle 4f
1:
    dec r8d
    jz 3f
.if \unit == 1
    movzx r9d, byte ptr [rdx]
.else
    movzx r9d, word ptr [rdx]
.endif
    test r9d, r9d
    jz 3f
.if \unit == 1
    mov byte ptr [rax], r9b
.else
    mov word ptr [rax], r9w
.endif
    add rdx, \unit
    add rax, \unit
    jmp 1b
3:
.if \unit == 1
    mov byte ptr [rax], 0
.else
    mov word ptr [rax], 0
.endif
4:
    ret
end \name
.endm

copy_nx StrCpyNXA, 1
copy_nx StrCpyNXW, 2

#include "guest_shell_counter.inc"

#include "guest_shell_security.inc"
#include "guest_shell_copy_encoding.inc"


// 批次推入：每次 CAS 重試將末項接到最新首項，深度以 16 位元回繞，序號只增加一次。
.macro push_list name
entry \name
    test rcx, 15
    jnz 2f
    test rdx, rdx
    jz 2f
    test rdx, 15
    jnz 2f
    test r8, r8
    jz 2f
    test r8, 15
    jnz 2f
    test rcx, rcx
    jz 2f
    mov r10, rcx
    mov r11, rdx
    mov [rsp + 8], rbx
    mov rax, [r10]
    mov rdx, [r10 + 8]
1:
    mov rcx, rdx
    and rcx, -16
    mov [r8], rcx
    lea rbx, [rax + 65536]
    add bx, r9w
    mov ecx, edx
    and ecx, 15
    or rcx, r11
    lock cmpxchg16b xmmword ptr [r10]
    jne 1b
    mov rax, rdx
    and rax, -16
    mov rbx, [rsp + 8]
    ret
2:
slow_end \name
.endm
push_list InterlockedPushListSList
push_list InterlockedPushListSListEx

#include "guest_rtl_run_string.inc"
#include "ole_build_version.h"

#include "message_metadata_layout.h"
entry GetMessagePos
    mov eax, dword ptr gs:[X64ARM_MESSAGE_X64_BASE+X64ARM_MESSAGE_POSITION]
    ret
end GetMessagePos
entry GetMessageTime
    mov eax, dword ptr gs:[X64ARM_MESSAGE_X64_BASE+X64ARM_MESSAGE_TIME]
    ret
end GetMessageTime
entry GetMessageExtraInfo
    mov rax, qword ptr gs:[X64ARM_MESSAGE_X64_BASE+X64ARM_MESSAGE_EXTRA]
    ret
end GetMessageExtraInfo
entry SetMessageExtraInfo
    mov rax, qword ptr gs:[X64ARM_MESSAGE_X64_BASE+X64ARM_MESSAGE_EXTRA]
    mov qword ptr gs:[X64ARM_MESSAGE_X64_BASE+X64ARM_MESSAGE_EXTRA], rcx
    ret
end SetMessageExtraInfo

#include "../../include/x64arm/windows_keyboard_model.h"

entry SwapMouseButton
    .byte 0x48,0xba
Lswap_patch:
    .quad 0
    mov rdx, qword ptr [rdx]
    xor eax, eax
    test ecx, ecx
    setne al
    xchg dword ptr [rdx+X64ARM_GUI_MOUSE_SWAP_OFFSET], eax
    ret
end SwapMouseButton
.globl _guest_SwapMouseButton_gui_timing_patch
.set _guest_SwapMouseButton_gui_timing_patch, Lswap_patch - _guest_SwapMouseButton

#include "guest_sh_linear.inc"

entry ByteSwapCrt64
    mov rax, rcx
    bswap rax
    ret
end ByteSwapCrt64

// CRT 整數常式使用 Windows 暫存器 ABI，不改動浮點或執行緒狀態。
.macro crt_abs name, result, source
entry \name
    mov \result, \source
    neg \result
    cmovs \result, \source
    ret
end \name
.endm
crt_abs CrtIntegerAbs32, eax, ecx
crt_abs CrtIntegerAbs64, rax, rcx

.macro crt_rotate name, op, result, source
entry \name
    mov \result, \source
    mov ecx, edx
    \op \result, cl
    ret
end \name
.endm
crt_rotate CrtIntegerRotateLeft32,  rol, eax, ecx
crt_rotate CrtIntegerRotateRight32, ror, eax, ecx
crt_rotate CrtIntegerRotateLeft64,  rol, rax, rcx
crt_rotate CrtIntegerRotateRight64, ror, rax, rcx

// 客體 errno 與 DOS error 各占四位元組，讀取時保留每一個客體執行緒的地址。
.macro crt_error_cells pointer, getter, setter, delta
entry \pointer
    mov rax, qword ptr gs:[GUEST_CRT_STATE_OFFSET]
.if \delta
    add rax, \delta
.endif
    ret
end \pointer

entry \getter
    test rcx, rcx
    jz 1f
    mov rax, qword ptr gs:[GUEST_CRT_STATE_OFFSET]
    mov eax, dword ptr [rax+\delta]
    mov dword ptr [rcx], eax
    xor eax, eax
    ret
1:
slow_end \getter

entry \setter
    mov rax, qword ptr gs:[GUEST_CRT_STATE_OFFSET]
    mov dword ptr [rax+\delta], ecx
    xor eax, eax
    ret
end \setter
.endm
crt_error_cells _errno, _get_errno, _set_errno, 0
crt_error_cells __doserrno, _get_doserrno, _set_doserrno, GUEST_CRT_DOSERRNO_DELTA

// 程序初始化時填入 CRT 指標資料格的位址。cdecl 返回，保留旗標。
.macro crt_startup_cell name
entry \name
    movabs rax, 0
    ret
end \name
.endm
#define CRT_STARTUP_CELL(symbol,offset) crt_startup_cell symbol
#include "crt_startup_cells.inc"
#undef CRT_STARTUP_CELL


// 比較使用暫存器，在轉交慢路徑前保留原參數。有效差值可由 XMM0 精確回傳。
entry _difftime32
    test ecx, ecx
    jle 1f
    test edx, edx
    jle 1f
    sub ecx, edx
    cvtsi2sd xmm0, ecx
    ret
1:
slow_end _difftime32

entry _difftime64
    mov r8, X64ARM_CRT_TIME64_MAX
    lea r9, [rcx-1]
    cmp r9, r8
    jae 1f
    lea r9, [rdx-1]
    cmp r9, r8
    jae 1f
    sub rcx, rdx
    jz Ldiff64_zero
    // 有效差值的絕對值小於 2^35。以最高位組成 binary64，可完整保留整數，
    // 也不必觸發一般 64 位元浮點轉換的捨入與例外檢查。
    mov rax, rcx
    sar rax, 63
    xor rcx, rax
    sub rcx, rax
    mov r8, rcx
    bsr rdx, r8
    mov ecx, 52
    sub ecx, edx
    shl r8, cl
    add edx, 1022
    shl rdx, 52
    add rdx, r8
    shl rax, 63
    or rdx, rax
    movq xmm0, rdx
    ret
Ldiff64_zero:
    pxor xmm0, xmm0
    ret
1:
slow_end _difftime64

entry ExfInterlockedCompareExchange64
    test cl, 7
    jne 1f
    mov rdx, [rdx]
    mov rax, [r8]
    lock cmpxchg qword ptr [rcx], rdx
    ret
1:
slow_end ExfInterlockedCompareExchange64

// VC6 的相容入口只清除 bool 回傳位元組。
entry CxxUncaughtVC6
    xor al, al
    ret
end CxxUncaughtVC6

#include "guest_icmp_replies.inc"

#include "guest_rtl_kernel_bitmap.inc"

#include "guest_rtl_table_queries.inc"

#include "guest_rtl_prefix.inc"

#include "guest_alpc_attributes.inc"
#include "guest_security_rm_control.inc"
#include "guest_nt_time_bias.inc"
#include "guest_kernel_processor.inc"
#include "guest_kernel_registers.inc"
#include "kernel_clock_layout.h"
entry KeQueryTimeIncrement
    mov eax, X64ARM_KERNEL_TICK_INCREMENT
    ret
end KeQueryTimeIncrement

#include "guest_driver_version.inc"

#include "guest_rtl_sid_array.inc"
#include "guest_desktop_dpi.inc"
#include "guest_security_access_mask.inc"

#include "guest_wow64_cpu_area.inc"
#include "guest_wow64_work_list.inc"

#include "guest_kernel_pool.inc"

#include "guest_kernel_identity.inc"

#include "guest_relative_sd.inc"
#include "guest_acl_information.inc"

// InitializeSRWLock：Windows 只把字組寫成 SRWLOCK_INIT。字組 bit1（有等待者，保留到最後一位等待者離開）為 0 時
// 一定沒有宿主等待中的 SRW 等待者，直接以 CAS 寫 0（字組在讀取後被改動就交回原服務）。bit1 為 1 時，bit2 起必須是
// 共用持有數，不會超過 2^20；更大的值是新配置記憶體的殘值，同樣直接清除。其餘交回原服務，由它檢查重新初始化等待中的物件。
entry InitializeSRWLock
    mov rax, qword ptr [rcx]
    test al, 2
    je 2f
    mov rdx, rax
    shr rdx, 22
    je 1f
2:
    xor edx, edx
    lock cmpxchg qword ptr [rcx], rdx
    jne 1f
    ret
1:
slow_end InitializeSRWLock

// ID3D12Resource::GetDesc（MSVC ABI：結構經 RDX 隱藏指標返回，RAX=RDX）：建立後不變的描述存在 [this+16] 指向的區塊。
// 沒有區塊（配置不足或已釋放）時尾跳原服務。
entry D3D12ResourceGetDesc
    mov r8, qword ptr [rcx + X64ARM_D3D12_RESOURCE_DESC_POINTER]
    test r8, r8
    je 1f
    movups xmm0, xmmword ptr [r8]
    movups xmm1, xmmword ptr [r8 + 16]
    movups xmm2, xmmword ptr [r8 + 32]
    mov r9, qword ptr [r8 + 48]
    movups xmmword ptr [rdx], xmm0
    movups xmmword ptr [rdx + 16], xmm1
    movups xmmword ptr [rdx + 32], xmm2
    mov qword ptr [rdx + 48], r9
    mov rax, rdx
    ret
1:
slow_end D3D12ResourceGetDesc
// D3D12 物件的 COM AddRef／Release：計數在物件自己的欄位。契約與 ComBridgeAddRef／ComBridgeRelease 相同，
// 最後一次（或計數異常）尾跳虛擬表前一格保存的同種類 Release 服務。
entry D3D12ObjectAddRef
    mov eax, 1
    lock xadd dword ptr [rcx + X64ARM_D3D12_OBJECT_REFERENCES], eax
    inc eax
    ret
end D3D12ObjectAddRef
entry D3D12ObjectRelease
    mov eax, dword ptr [rcx + X64ARM_D3D12_OBJECT_REFERENCES]
1:
    cmp eax, 1
    ja 2f
    mov rax, qword ptr [rcx]
    jmp qword ptr [rax - 8]
2:
    lea r8d, [rax - 1]
    lock cmpxchg dword ptr [rcx + X64ARM_D3D12_OBJECT_REFERENCES], r8d
    jne 1b
    mov eax, r8d
    ret
end D3D12ObjectRelease

// D3D11 的 16 位元組計數格。+0 為公開引用，+4 為裝置計數格的相對位移
// （以 16 位元組為單位）。裝置自己的 +4 非零表示須回宿主檢查跨執行緒鎖。
// 缺少鏡像或跨頁輸出時保留原 RCX／RDX，交回相同 ABI 的完整服務。
.macro d3d11_query_cell bytes
    mov r8, qword ptr [rcx + 8]
    movsxd r9, dword ptr [r8 + 4]
    test r9, r9
    je 9f
    shl r9, 4
    cmp dword ptr [r8 + r9 + 4], 0
    jne 9f
    mov eax, edx
    and eax, 4095
    cmp eax, (4096 - \bytes)
    ja 9f
    test rdx, rdx
    je 9f
.endm
entry D3D11BufferGetDesc
    d3d11_query_cell 24
    // +8 保存完整 ByteWidth，+12 依序保存 Bind、Usage、CPUAccess、Misc、Stride。
    mov r9d, dword ptr [r8 + 12]
    mov eax, dword ptr [r8 + 8]
    mov dword ptr [rdx], eax
    movzx eax, r9b
    mov dword ptr [rdx + 8], eax
    shr r9d, 8
    mov eax, r9d
    and eax, 3
    mov dword ptr [rdx + 4], eax
    shr r9d, 2
    mov eax, r9d
    and eax, 3
    shl eax, 16
    mov dword ptr [rdx + 12], eax
    shr r9d, 2
    mov eax, r9d
    and eax, 0x7ff
    mov dword ptr [rdx + 16], eax
    shr r9d, 11
    mov dword ptr [rdx + 20], r9d
    xor eax, eax
    ret
9:
slow_end D3D11BufferGetDesc

entry D3D11GetResource
    d3d11_query_cell 8
    // 檢視保有內部引用。即使公開計數已為零也可重新取得，溢位則不修改。
    mov r9, qword ptr [r8 + 8]
    mov r10, qword ptr [r9 + 8]
    mov eax, dword ptr [r10]
1:
    lea r11d, [rax + 1]
    test r11d, r11d
    je 9f
    lock cmpxchg dword ptr [r10], r11d
    jne 1b
    mov qword ptr [rdx], r9
    xor eax, eax
    ret
9:
slow_end D3D11GetResource

// modf／modff：以整數位元拆出整數部分，不受 MXCSR 的捨入、DAZ／FTZ 影響。XMM1 為揮發暫存器。
// 小數部分的減法在有限正規輸入上一定精確。無限大與 NaN 交回原服務。
.macro split_fraction name, width, fraction, bias, max_exponent
entry \name
.if \width == 64
    movq rax, xmm0
.else
    movd eax, xmm0
.endif
    mov r8, rax
    shr r8, \fraction
    and r8d, \max_exponent
    cmp r8d, \max_exponent
    je 1f
    sub r8d, \bias
    jb 3f
    mov ecx, \fraction
    sub ecx, r8d
    jbe 2f
    // 清掉 ECX 個小數位元。
    mov r9, rax
    shr r9, cl
    shl r9, cl
.if \width == 64
    mov qword ptr [rdx], r9
    cmp r9, rax
    je 4f
    movq xmm1, r9
    subsd xmm0, xmm1
.else
    mov dword ptr [rdx], r9d
    cmp r9d, eax
    je 4f
    movd xmm1, r9d
    subss xmm0, xmm1
.endif
    ret
2:
    // 沒有小數位元：整數部分是原值，小數部分是同號的零。
.if \width == 64
    mov qword ptr [rdx], rax
.else
    mov dword ptr [rdx], eax
.endif
4:
    shr rax, \width - 1
    shl rax, \width - 1
.if \width == 64
    movq xmm0, rax
.else
    movd xmm0, eax
.endif
    ret
3:
    // 絕對值小於 1：整數部分是同號的零，小數部分是原值。
    shr rax, \width - 1
    shl rax, \width - 1
.if \width == 64
    mov qword ptr [rdx], rax
.else
    mov dword ptr [rdx], eax
.endif
    ret
1:
slow_end \name
.endm
split_fraction CrtModf, 64, 52, 1023, 2047
split_fraction CrtModff, 32, 23, 127, 255

// __RTDynamicCast(物件, vfDelta, 來源型別, 目標型別, isReference)：走訪物件自己的類別階層，判定與 dynamic_cast_pointer 相同。
// 這裡只處理定位表 revision 1、沒有建構位移與虛擬基底、來源與目標各出現至多一次的階層；其餘，以及要拋出 bad_cast 的
// 參考轉型，還原參數後交回原服務。RCX／RDX 與中間值存在呼叫端配置的 32 位元組參數區。
// 型別相同的判定：同一個 TypeDescriptor，或裝飾名稱（+16，8 位元組對齊）逐字相同。
.macro rtti_same_type other, match
    cmp r11, \other
    je \match
    mov r10, qword ptr [r11 + 16]
    cmp r10, qword ptr [\other + 16]
    // 裝飾名稱至少七個字元，首個 8 位元組不同時名稱必定不同。
    jne 8f
    movq xmm4, rcx
    movq xmm5, rdx
    xor ecx, ecx
    pxor xmm3, xmm3
7:
    movq xmm0, qword ptr [r11 + rcx + 16]
    movq xmm1, qword ptr [\other + rcx + 16]
    pcmpeqb xmm1, xmm0
    pcmpeqb xmm0, xmm3
    pmovmskb edx, xmm1
    pmovmskb r10d, xmm0
    xor edx, 0xffff
    or edx, 0x200
    bsf edx, edx
    bsf r10d, r10d
    // R10D 為第一個 NUL（沒有時為 8），EDX 為第一個相異位元組（沒有時為 9）。
    cmp r10d, edx
    jae 6f
    add rcx, 8
    cmp r10d, 8
    je 7b
    movq rcx, xmm4
    movq rdx, xmm5
    jmp \match
6:
    movq rcx, xmm4
    movq rdx, xmm5
8:
.endm

entry CrtDynamicCast
    test rcx, rcx
    jne 1f
    xor eax, eax
    ret
1:
    mov qword ptr [rsp + 8], rcx
    mov qword ptr [rsp + 16], rdx
    cmp rcx, 0x10000
    jb Lrtti_slow
    cmp r8, 0x10000
    jb Lrtti_slow
    cmp r9, 0x10000
    jb Lrtti_slow
    mov r10, r8
    or r10, r9
    test r10b, 7
    jne Lrtti_slow
    mov rax, qword ptr [rcx]
    // 定位表與虛擬表同屬一個映像；沒有 RTTI 的類別在這一格是其他資料，相距太遠就不解參照。
    mov r10, qword ptr [rax - 8]
    mov r11, r10
    sub r11, rax
    add r11, 0x10000000
    cmp r11, 0x20000000
    jae Lrtti_slow
    test r10b, 3
    jne Lrtti_slow
    cmp dword ptr [r10], 1
    jne Lrtti_slow
    cmp dword ptr [r10 + 8], 0
    jne Lrtti_slow
    // 來源子物件相對完整物件的位移。
    mov r11d, dword ptr [r10 + 4]
    sub r11d, edx
    mov dword ptr [rsp + 24], r11d
    mov r11d, dword ptr [r10 + 20]
    mov rax, r10
    sub rax, r11
    mov r10d, dword ptr [r10 + 16]
    add r10, rax
    mov r11d, dword ptr [r10 + 8]
    lea ecx, [r11 - 1]
    cmp ecx, 255
    ja Lrtti_slow
    mov dword ptr [rsp + 28], r11d
    mov ecx, dword ptr [r10 + 12]
    add rcx, rax
    // [rsp+32]／[rsp+36]：來源與目標的節點索引，-1 表示尚未找到。
    mov qword ptr [rsp + 32], -1
    xor edx, edx
Lrtti_next:
    mov r10d, dword ptr [rcx + rdx * 4]
    add r10, rax
    cmp dword ptr [r10 + 12], -1
    jne Lrtti_slow
    mov r11d, dword ptr [r10]
    add r11, rax
    test r11b, 7
    jne Lrtti_slow
    mov r10d, dword ptr [r10 + 8]
    cmp r10d, dword ptr [rsp + 24]
    jne Lrtti_target
    rtti_same_type r8, Lrtti_source_found
    jmp Lrtti_target
Lrtti_source_found:
    cmp dword ptr [rsp + 32], -1
    jne Lrtti_slow
    mov dword ptr [rsp + 32], edx
Lrtti_target:
    rtti_same_type r9, Lrtti_target_found
    jmp Lrtti_advance
Lrtti_target_found:
    cmp dword ptr [rsp + 36], -1
    jne Lrtti_slow
    mov dword ptr [rsp + 36], edx
Lrtti_advance:
    inc edx
    cmp edx, dword ptr [rsp + 28]
    jb Lrtti_next
    mov r10d, dword ptr [rsp + 36]
    mov r11d, dword ptr [rsp + 32]
    mov edx, r10d
    or edx, r11d
    js Lrtti_null
    mov edx, dword ptr [rcx + r10 * 4]
    add rdx, rax
    sub r11d, r10d
    jb Lrtti_cross
    je Lrtti_result
    cmp r11d, dword ptr [rdx + 4]
    ja Lrtti_cross
    // 向下轉型：以目標類別自己的階層檢查來源是否為公開基底；舊 metadata 沒有這份階層，交回原服務。
    test dword ptr [rdx + 20], 0x40
    je Lrtti_slow
    mov r10d, dword ptr [rdx + 24]
    add r10, rax
    cmp r11d, dword ptr [r10 + 8]
    jae Lrtti_slow
    mov r10d, dword ptr [r10 + 12]
    add r10, rax
    mov r10d, dword ptr [r10 + r11 * 4]
    test dword ptr [rax + r10 + 20], 13
    je Lrtti_result
Lrtti_cross:
    // 交叉轉型：兩者都必須是完整物件的公開且不含糊的基底。
    test dword ptr [rdx + 20], 9
    jne Lrtti_null
    mov r10d, dword ptr [rsp + 32]
    mov r10d, dword ptr [rcx + r10 * 4]
    test dword ptr [rax + r10 + 20], 9
    jne Lrtti_null
Lrtti_result:
    movsxd rax, dword ptr [rdx + 8]
    mov r10d, dword ptr [rsp + 24]
    add r10d, dword ptr [rsp + 16]
    mov rcx, qword ptr [rsp + 8]
    sub rcx, r10
    add rax, rcx
    ret
Lrtti_null:
    xor eax, eax
    cmp dword ptr [rsp + 40], eax
    jne Lrtti_slow
    ret
Lrtti_slow:
    mov rcx, qword ptr [rsp + 8]
    mov rdx, qword ptr [rsp + 16]
slow_end CrtDynamicCast

// vkUpdateDescriptorSets(RCX=裝置, EDX=寫入筆數, R8=寫入陣列, R9D=複製筆數)：把寫入複製到本執行緒的佇列，由宿主在綁定前整批套用
//（契約見 vulkan_descriptor_ring.hpp）。只收 1～16 筆、每筆一個描述元、沒有 pNext、描述元集與佇列目前項目相同者；其餘（換描述元集、
// 佇列已滿、複製、陣列）交回原服務，由它從頭處理整個呼叫——已錄下的前段會以相同內容再寫一次，結果相同。
// R9D 已核對為零，借作陣列位移，尾跳前還原；R10 留著佇列位址，宿主據此辨識佇列。
entry vkUpdateDescriptorSets
    mov r10, qword ptr gs:[X64ARM_VULKAN_RING_X64_OFFSET]
    test r10, r10
    je 9f
    test r9d, r9d
    jne 9f
    lea eax, [rdx - 1]
    cmp eax, 15
    ja 9f
    xor r9d, r9d
2:
    mov rax, qword ptr [r8 + r9 + 16]
    cmp rax, qword ptr [r10 + X64ARM_VULKAN_RING_CURRENT]
    jne 8f
    cmp dword ptr [r8 + r9], 35
    jne 8f
    cmp qword ptr [r8 + r9 + 8], 0
    jne 8f
    cmp dword ptr [r8 + r9 + 32], 1
    jne 8f
    mov r11d, dword ptr [r10 + X64ARM_VULKAN_RING_TAIL]
    mov eax, r11d
    sub eax, dword ptr [r10 + X64ARM_VULKAN_RING_HEAD]
    cmp eax, X64ARM_VULKAN_RING_CAPACITY
    jae 8f
    and r11d, X64ARM_VULKAN_RING_CAPACITY - 1
    lea r11, [r11 + r11 * 2]
    shl r11, 4
    add r11, r10
    mov eax, dword ptr [r8 + r9 + 36]
    cmp eax, 10
    ja 8f
    mov dword ptr [r11 + X64ARM_VULKAN_RING_RECORDS + X64ARM_VULKAN_RECORD_TYPE], eax
    movups xmm0, xmmword ptr [r8 + r9 + 16]
    movups xmmword ptr [r11 + X64ARM_VULKAN_RING_RECORDS], xmm0
    // 類型決定唯一有效的資訊指標：0～3、10 為影像，4～5 為 texel 檢視，6～9 為緩衝。其餘指標可以是無效位址。
    cmp eax, 6
    jb 3f
    cmp eax, 10
    je 4f
    mov rax, qword ptr [r8 + r9 + 48]
    jmp 5f
3:
    cmp eax, 4
    jb 4f
    mov rax, qword ptr [r8 + r9 + 56]
    test rax, rax
    je 8f
    mov rax, qword ptr [rax]
    mov qword ptr [r11 + X64ARM_VULKAN_RING_RECORDS + X64ARM_VULKAN_RECORD_INFO], rax
    jmp 6f
4:
    mov rax, qword ptr [r8 + r9 + 40]
5:
    test rax, rax
    je 8f
    movups xmm0, xmmword ptr [rax]
    movups xmmword ptr [r11 + X64ARM_VULKAN_RING_RECORDS + X64ARM_VULKAN_RECORD_INFO], xmm0
    mov rax, qword ptr [rax + 16]
    mov qword ptr [r11 + X64ARM_VULKAN_RING_RECORDS + X64ARM_VULKAN_RECORD_INFO + 16], rax
6:
    inc dword ptr [r10 + X64ARM_VULKAN_RING_TAIL]
    add r9d, 64
    mov eax, r9d
    shr eax, 6
    cmp eax, edx
    jb 2b
    ret
8:
    xor r9d, r9d
9:
slow_end vkUpdateDescriptorSets

.globl _guest_thread_end
_guest_thread_end:
