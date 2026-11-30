#define _WIN32_WINNT 0x0602
#include <windows.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>

// 這個客體 DLL 與直接呼叫 Win32 的程式共用同一個排程器、等待佇列與工作集區。
unsigned WINAPI __std_parallel_algorithms_hw_threads(void) {
    static unsigned cached;
    unsigned count = __atomic_load_n(&cached, __ATOMIC_RELAXED);
    if (count) return count;
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    count = info.dwNumberOfProcessors;
    __atomic_store_n(&cached, count, __ATOMIC_RELAXED);
    return count;
}

PTP_WORK WINAPI __std_create_threadpool_work(PTP_WORK_CALLBACK callback, void* context, PTP_CALLBACK_ENVIRON environment) {
    return CreateThreadpoolWork(callback, context, environment);
}
void WINAPI __std_submit_threadpool_work(PTP_WORK work) { SubmitThreadpoolWork(work); }
void WINAPI __std_bulk_submit_threadpool_work(PTP_WORK work, size_t count) {
    for (size_t i = 0; i < count; ++i) SubmitThreadpoolWork(work);
}
void WINAPI __std_wait_for_threadpool_work_callbacks(PTP_WORK work, BOOL cancel) {
    WaitForThreadpoolWorkCallbacks(work, cancel);
}
void WINAPI __std_close_threadpool_work(PTP_WORK work) { CloseThreadpoolWork(work); }

int WINAPI __std_atomic_wait_direct(const void* address, void* expected, size_t width, DWORD timeout) {
    return WaitOnAddress((volatile void*)address, expected, width, timeout);
}
void WINAPI __std_execution_wait_on_uchar(const volatile unsigned char* address, unsigned char expected) {
    WaitOnAddress((volatile void*)address, &expected, sizeof expected, INFINITE);
}
void WINAPI __std_atomic_notify_one_direct(const void* address) { WakeByAddressSingle((void*)address); }
void WINAPI __std_atomic_notify_all_direct(const void* address) { WakeByAddressAll((void*)address); }
void WINAPI __std_execution_wake_by_address_all(const void* address) { WakeByAddressAll((void*)address); }

uint64_t WINAPI __std_atomic_wait_get_deadline(uint64_t timeout) {
    return timeout == UINT64_MAX ? UINT64_MAX : GetTickCount64() + timeout;
}
DWORD WINAPI __std_atomic_wait_get_remaining_timeout(uint64_t deadline) {
    if (deadline == UINT64_MAX) return INFINITE;
    const uint64_t now = GetTickCount64();
    if (deadline <= now) return 0;
    const uint64_t remaining = deadline - now;
    const DWORD ten_days = 864000000;
    return remaining > ten_days ? ten_days : (DWORD)remaining;
}
// 此版本的最低執行環境已具備 WaitOnAddress，舊 ABI 以層級 3 表示。
DWORD WINAPI __std_atomic_set_api_level(DWORD requested) { (void)requested; return 3; }

enum { bucket_count = 256 };
static unsigned bucket(const void* address) {
    uintptr_t bits = (uintptr_t)address;
    bits ^= bits >> 16;
    return (unsigned)(bits ^ (bits >> 8)) & (bucket_count - 1);
}
struct __attribute__((aligned(64))) MutexSlot { SRWLOCK lock; };
static struct MutexSlot mutexes[bucket_count];
SRWLOCK* WINAPI __std_atomic_get_mutex(const void* address) { return &mutexes[bucket(address)].lock; }

struct Waiter {
    const void* address;
    CONDITION_VARIABLE changed;
    struct Waiter* next;
    struct Waiter** link;
};
struct WaitBucket { SRWLOCK lock; struct Waiter* head; };
static struct WaitBucket waiting[bucket_count];
typedef bool (WINAPI *Equal)(const void*, void*, size_t, void*);

int WINAPI __std_atomic_wait_indirect(const void* address, void* expected, size_t width, void* context,
                                      Equal equal, DWORD timeout) {
    struct WaitBucket* group = &waiting[bucket(address)];
    AcquireSRWLockExclusive(&group->lock);
    struct Waiter self = {address, CONDITION_VARIABLE_INIT, group->head, &group->head};
    if (self.next) self.next->link = &self.next;
    group->head = &self;
    BOOL result = TRUE;
    while (equal(address, expected, width, context)) {
        result = SleepConditionVariableSRW(&self.changed, &group->lock, timeout, 0);
        if (!result || timeout != INFINITE) break;
    }
    *self.link = self.next;
    if (self.next) self.next->link = self.link;
    ReleaseSRWLockExclusive(&group->lock);
    return result;
}
static void notify_indirect(const void* address, bool all) {
    struct WaitBucket* group = &waiting[bucket(address)];
    AcquireSRWLockExclusive(&group->lock);
    for (struct Waiter* w = group->head; w; w = w->next) {
        if (w->address == address) {
            WakeConditionVariable(&w->changed);
            if (!all) break;
        }
    }
    ReleaseSRWLockExclusive(&group->lock);
}
void WINAPI __std_atomic_notify_one_indirect(const void* address) { notify_indirect(address, false); }
void WINAPI __std_atomic_notify_all_indirect(const void* address) { notify_indirect(address, true); }

void* WINAPI __std_calloc_crt(size_t count, size_t size) { return calloc(count, size); }
void WINAPI __std_free_crt(void* ptr) { free(ptr); }

// syncstream 的每個物件在最後一次釋放前一直取得同一把鎖。
struct SharedEntry { const void* key; size_t references; SRWLOCK mutex; struct SharedEntry* next; };
struct SharedBucket { SRWLOCK lock; struct SharedEntry* head; };
static struct SharedBucket shared[bucket_count];
SRWLOCK* WINAPI __std_acquire_shared_mutex_for_instance(const void* key) {
    struct SharedBucket* group = &shared[bucket(key)];
    AcquireSRWLockExclusive(&group->lock);
    struct SharedEntry* e = group->head;
    while (e && e->key != key) e = e->next;
    if (!e) {
        e = calloc(1, sizeof *e);
        if (e) { e->key = key; e->next = group->head; group->head = e; }
    }
    if (e) ++e->references;
    ReleaseSRWLockExclusive(&group->lock);
    return e ? &e->mutex : NULL;
}
void WINAPI __std_release_shared_mutex_for_instance(const void* key) {
    struct SharedBucket* group = &shared[bucket(key)];
    AcquireSRWLockExclusive(&group->lock);
    for (struct SharedEntry** link = &group->head; *link; link = &(*link)->next) {
        struct SharedEntry* e = *link;
        if (e->key == key) {
            if (!--e->references) { *link = e->next; free(e); }
            break;
        }
    }
    ReleaseSRWLockExclusive(&group->lock);
}

BOOL WINAPI StlAtomicEntry(HINSTANCE module, DWORD reason, void* reserved) {
    (void)module;
    if (reason == DLL_PROCESS_DETACH && !reserved) {
        for (unsigned i = 0; i < bucket_count; ++i) {
            struct SharedEntry* e = shared[i].head;
            while (e) {
                struct SharedEntry* next = e->next;
                free(e);
                e = next;
            }
            shared[i].head = NULL;
        }
    }
    return TRUE;
}

unsigned char WINAPI __std_atomic_compare_exchange_128(volatile long long* address, long long high,
                                                       long long low, long long* expected) {
#ifdef _WIN64
    long long observed_low = expected[0], observed_high = expected[1];
    unsigned char exchanged;
    __asm__ volatile("lock cmpxchg16b %1"
                     : "=@ccz"(exchanged), "+m"(*(volatile unsigned char (*)[16])address),
                       "+a"(observed_low), "+d"(observed_high)
                     : "b"(low), "c"(high) : "memory");
    if (!exchanged) { expected[0] = observed_low; expected[1] = observed_high; }
    return exchanged;
#else
    (void)address; (void)high; (void)low; (void)expected;
    abort();
#endif
}
char WINAPI __std_atomic_has_cmpxchg16b(void) {
#ifdef _WIN64
    return 1;
#else
    abort();
#endif
}

#include "guest_stl_tzdb.inc"
