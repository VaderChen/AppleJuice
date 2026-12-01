/* 舊版 C++ 標準函式庫與對應 CRT 共用配置失敗處理常式。 */
#define ENTRY __declspec(dllexport)
typedef __SIZE_TYPE__ Size;
typedef int (__cdecl *NewHandler)(Size);
#include "crt_new_handler_layout.h"
extern NewHandler new_handlers[new_provider_count];
__declspec(dllimport) void __stdcall Sleep(unsigned);
__declspec(dllimport) void* __stdcall GetProcessHeap(void);
__declspec(dllimport) void* __stdcall HeapAlloc(void*,unsigned,Size);

typedef void (__cdecl *ThrowBadAlloc)(unsigned);
ENTRY __attribute__((section(".rdata$stdthrow"))) const volatile ThrowBadAlloc cppNewFailure=0;
static void* allocate_cpp(unsigned slot,unsigned version,Size size) {
    void* heap=GetProcessHeap();
    for(;;){
        /* 直接使用 CRT 共用的程序 heap，malloc 的 _new_mode 不參與 C++ 重試。 */
        void* block=HeapAlloc(heap,0,size?size:1);
        if(block)return block;
        NewHandler handler=__atomic_load_n(new_handlers+slot,__ATOMIC_ACQUIRE);
        if(!handler || !handler(size)){
            if(version>=80)cppNewFailure(slot);
            return 0;
        }
    }
}

typedef void (__cdecl *StdNewHandler)(void);
static StdNewHandler std_new_handlers[new_provider_count] __attribute__((section(".data")));
ENTRY StdNewHandler vc14StdNewHandler __attribute__((section(".data")));
ENTRY StdNewHandler __cdecl vc14_std_get_handler(void) {
    return __atomic_load_n(&vc14StdNewHandler,__ATOMIC_ACQUIRE);
}
static unsigned std_handler_locks[new_provider_count] __attribute__((section(".data")));
/* C++ 安裝 void() 處理常式，所屬 CRT 以 int(size_t) 轉接。只在替換兩個欄位時持鎖，
   呼叫處理常式前已放鎖，處理常式可自行更換設定或拋出例外。 */
static StdNewHandler set_std_handler(unsigned slot, StdNewHandler next, NewHandler adapter) {
    while (__atomic_exchange_n(std_handler_locks+slot,1,__ATOMIC_ACQUIRE)) Sleep(0);
    StdNewHandler previous=__atomic_exchange_n(std_new_handlers+slot,next,__ATOMIC_ACQ_REL);
    __atomic_store_n(new_handlers+slot,next?adapter:0,__ATOMIC_RELEASE);
    __atomic_store_n(std_handler_locks+slot,0,__ATOMIC_RELEASE);
    return previous;
}
#define STD_RESET_false(tag,slot)
#define STD_RESET_true(tag,slot) \
    ENTRY StdNewHandler __cdecl tag##_std_reset_handler(int zero) {(void)zero;return set_std_handler(slot,0,0);}
#define CRT_STD_NEW(tag, library, crt, slot, reset, version) \
    _Static_assert(slot<new_provider_count,"CRT new-handler slot"); \
    enum {tag##_slot=slot}; \
    static int __cdecl tag##_std_adapter(Size unused) { \
        (void)unused; \
        StdNewHandler h=__atomic_load_n(std_new_handlers+slot,__ATOMIC_ACQUIRE); \
        if(!h)return 0; \
        h();return 1; \
    } \
    ENTRY StdNewHandler __cdecl tag##_std_set_handler(StdNewHandler next) {return set_std_handler(slot,next,tag##_std_adapter);} \
    STD_RESET_##reset(tag,slot) \
    ENTRY void* __cdecl tag##_cpp_new(Size size) {return allocate_cpp(slot,version,size);}
#include "crt_std_new_handlers.inc"
#undef CRT_STD_NEW
#define STD_QUERY(tag) ENTRY StdNewHandler __cdecl tag##_std_get_handler(void) { \
    return __atomic_load_n(std_new_handlers+tag##_slot,__ATOMIC_ACQUIRE); }
STD_QUERY(vc11)
STD_QUERY(vc12)
#undef STD_QUERY
