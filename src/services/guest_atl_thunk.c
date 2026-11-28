/* 每頁放 256 個獨立的 WNDPROC 入口。入口發布後保持唯讀，重新初始化只更新客體資料。 */
#define _WIN32_WINNT 0x0601
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>
#include <stdint.h>

enum { page_size = 4096, stub_size = 16, slot_count = page_size / stub_size };
typedef struct Pool Pool;
typedef struct Slot Slot;
struct Slot {
    WNDPROC target;
    SIZE_T first;
    Pool *owner;
    Slot *next_free;
};
struct Pool {
    BYTE code[slot_count][stub_size];
    Slot slots[slot_count];
    Slot *free;
    unsigned live;
    Pool *previous, *next;
};
_Static_assert(offsetof(Slot, first) == sizeof(void *), "回呼資料 ABI");
_Static_assert(offsetof(Pool, slots) == page_size, "程式與資料必須分頁");

extern const BYTE atl_stub_start[], atl_stub_pointer[], atl_stub_end[];
static SRWLOCK lock = SRWLOCK_INIT;
static Pool *pools;

static Pool *create_pool(void) {
    Pool *pool = VirtualAlloc(NULL, sizeof(Pool), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!pool) return NULL;
    SIZE_T length = (uintptr_t)atl_stub_end - (uintptr_t)atl_stub_start;
    SIZE_T operand = (uintptr_t)atl_stub_pointer - (uintptr_t)atl_stub_start;
    for (unsigned i = 0; i < slot_count; ++i) {
        Slot *slot = &pool->slots[i];
        slot->owner = pool;
        slot->next_free = pool->free;
        pool->free = slot;
        for (SIZE_T j = 0; j < length; ++j) pool->code[i][j] = atl_stub_start[j];
        /* 指標立即值沒有自然對齊。兩種客體 ABI 均採 little-endian。 */
        for (SIZE_T j = 0; j < sizeof(slot); ++j)
            pool->code[i][operand + j] = (BYTE)((uintptr_t)slot >> (j * 8));
    }
    DWORD old;
    if (!VirtualProtect(pool->code, page_size, PAGE_EXECUTE_READ, &old) ||
        !FlushInstructionCache(GetCurrentProcess(), pool->code, page_size)) {
        DWORD error = GetLastError();
        VirtualFree(pool, 0, MEM_RELEASE);
        SetLastError(error);
        return NULL;
    }
    return pool;
}

Slot *WINAPI AtlThunk_AllocateData(void) {
    AcquireSRWLockExclusive(&lock);
    Pool *pool = pools;
    while (pool && !pool->free) pool = pool->next;
    if (!pool) {
        pool = create_pool();
        if (!pool) {
            DWORD error = GetLastError();
            ReleaseSRWLockExclusive(&lock);
            SetLastError(error);
            return NULL;
        }
        pool->next = pools;
        if (pools) pools->previous = pool;
        pools = pool;
    }
    Slot *slot = pool->free;
    pool->free = slot->next_free;
    ++pool->live;
    ReleaseSRWLockExclusive(&lock);
    return slot;
}

void WINAPI AtlThunk_InitData(Slot *slot, WNDPROC proc, SIZE_T first) {
    slot->first = first;
    slot->target = proc;
}

WNDPROC WINAPI AtlThunk_DataToCode(Slot *slot) {
    if (!slot) return NULL;
    Pool *pool = slot->owner;
    return (WNDPROC)(uintptr_t)pool->code[slot - pool->slots];
}

void WINAPI AtlThunk_FreeData(Slot *slot) {
    if (!slot) return;
    AcquireSRWLockExclusive(&lock);
    Pool *pool = slot->owner;
    slot->target = NULL;
    slot->first = 0;
    slot->next_free = pool->free;
    pool->free = slot;
    if (--pool->live == 0) {
        if (pool->next) pool->next->previous = pool->previous;
        if (pool->previous) pool->previous->next = pool->next;
        else pools = pool->next;
        VirtualFree(pool, 0, MEM_RELEASE);
    }
    ReleaseSRWLockExclusive(&lock);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved) {
    (void)instance;
    if (reason == DLL_PROCESS_DETACH && !reserved) {
        while (pools) {
            Pool *pool = pools;
            pools = pool->next;
            VirtualFree(pool, 0, MEM_RELEASE);
        }
    }
    return TRUE;
}
