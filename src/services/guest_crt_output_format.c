/* 每個 CRT 各持有一個旗標。具名緩衝區入口把該次呼叫的選項傳給既有的
   常駐格式化核心，浮點、地區及錯誤回退仍帶著同一份選項。 */
#include <stdarg.h>
#include "crt_output_format.h"
typedef __SIZE_TYPE__ Size;
typedef unsigned long long Options;
#define ENTRY __declspec(dllexport)
#define IMPORT __declspec(dllimport)
IMPORT int __stdcall IsBadReadPtr(const void *,Size);
IMPORT int __stdcall IsBadWritePtr(void *,Size);
typedef __INTPTR_TYPE__ (__stdcall *CrtCodePointer)(void);
IMPORT int __stdcall IsBadCodePtr(CrtCodePointer);

/* EH 使用的資料長度在兩種 ABI 都是 UINT，頁面權限由客體記憶體服務判定。 */
ENTRY int __cdecl crtValidateRead(const void *address,unsigned bytes) {
    return !IsBadReadPtr(address,bytes);
}
ENTRY int __cdecl crtValidateWrite(void *address,unsigned bytes) {
    return !IsBadWritePtr(address,bytes);
}
ENTRY int __cdecl crtValidateExecute(CrtCodePointer address) {
    return !IsBadCodePtr(address);
}

IMPORT long __stdcall GetCurrentPackageId(unsigned*,unsigned char*);
/* 程序套件身分在整個生命週期內固定，所有版本的 CRT 查詢同一個客體程序。 */
ENTRY int __cdecl crtIsPackagedApp(void) {
    enum { unknown, desktop, packaged };
    static unsigned identity __attribute__((section(".data")));
    unsigned result=__atomic_load_n(&identity,__ATOMIC_ACQUIRE);
    if(result==unknown){
        unsigned length=0;
        long status=GetCurrentPackageId(&length,0);
        if(status==0 || status==122)result=packaged;
        else if(status==15700)result=desktop;
        if(result!=unknown)__atomic_store_n(&identity,result,__ATOMIC_RELEASE);
    }
    return result==packaged;
}
IMPORT int __cdecl _set_errno(int);
IMPORT void __cdecl _invalid_parameter_noinfo(void);
#define COMMON(name) IMPORT int __cdecl name(Options,void*,Size,const void*,void*,va_list)
COMMON(__stdio_common_vsprintf);
COMMON(__stdio_common_vswprintf);
COMMON(__stdio_common_vsprintf_s);
COMMON(__stdio_common_vswprintf_s);
#undef COMMON
#define LIMITED(name) IMPORT int __cdecl name(Options,void*,Size,Size,const void*,void*,va_list)
LIMITED(__stdio_common_vsnprintf_s);
LIMITED(__stdio_common_vsnwprintf_s);
#undef LIMITED

enum {
    provider_count=0
#define CRT_FORMAT_PROVIDER(tag, module, index) +1
#include "crt_output_format_providers.inc"
#undef CRT_FORMAT_PROVIDER
};
/* 這些 CRT 程序全域值必須位在同一個已映射的可寫資料區段。 */
ENTRY __attribute__((section(".data"))) unsigned output_flags[provider_count];

typedef int (__cdecl *NewHandler)(Size);
/* 指標與模式屬於程序中的各版 CRT。客體快路徑與宿主配置失敗回退都使用這些格位。 */
/* VC7／VC7.1 各有自己的欄位，偵錯 CRT 沿用第 6 欄。 */
#include "crt_new_handler_layout.h"
ENTRY __attribute__((section(".data"))) NewHandler new_handlers[new_provider_count];
ENTRY __attribute__((section(".data"))) int new_modes[new_provider_count];
/* 宿主在映像初始化時綁定各版 CRT 的原始配置入口。等待交由客體排程器處理。 */
typedef struct {
    void* (__cdecl *allocate)(Size);
    void* (__cdecl *allocate_zero)(Size, Size);
    void* (__cdecl *resize)(void*, Size);
    void* (__cdecl *resize_zero)(void*, Size, Size);
} RetryHeap;
ENTRY __attribute__((section(".data"))) RetryHeap retry_heaps[provider_count];
static unsigned retry_limits[provider_count] __attribute__((section(".data"))) = {0};
IMPORT void __stdcall Sleep(unsigned);

static int retry_after_failure(unsigned index, unsigned* delay) {
    if (!__atomic_load_n(&retry_limits[index], __ATOMIC_ACQUIRE)) return 0;
    Sleep(*delay);
    const unsigned limit = __atomic_load_n(&retry_limits[index], __ATOMIC_ACQUIRE);
    if (*delay > limit || limit - *delay < 1000) return 0;
    *delay += 1000;
    return 1;
}

#define RETRY_ALLOC(call, can_retry) \
    unsigned delay = 0; \
    void* block; \
    do { block = (call); } while (!block && (can_retry) && retry_after_failure(i, &delay)); \
    return block;
#define CRT_ALLOCATION_PROVIDER(tag, module, index) \
    ENTRY unsigned __cdecl tag##__set_malloc_crt_max_wait(unsigned limit) { \
        return __atomic_exchange_n(&retry_limits[index], limit, __ATOMIC_ACQ_REL); \
    } \
    ENTRY void* __cdecl tag##__malloc_crt(Size size) { \
        const unsigned i=index; RETRY_ALLOC(retry_heaps[i].allocate(size), 1) \
    } \
    ENTRY void* __cdecl tag##__calloc_crt(Size count, Size size) { \
        const unsigned i=index; RETRY_ALLOC(retry_heaps[i].allocate_zero(count, size), 1) \
    } \
    ENTRY void* __cdecl tag##__realloc_crt(void* ptr, Size size) { \
        const unsigned i=index; RETRY_ALLOC(retry_heaps[i].resize(ptr, size), size) \
    } \
    ENTRY void* __cdecl tag##__recalloc_crt(void* ptr, Size count, Size size) { \
        const unsigned i=index; RETRY_ALLOC(retry_heaps[i].resize_zero(ptr, count, size), count && size) \
    }
#include "crt_allocation_providers.inc"
#undef CRT_ALLOCATION_PROVIDER
#undef RETRY_ALLOC

#ifdef __i386__
/* VC8 的修飾入口以 ECX／EDX 傳遞參數，配置策略與同版 cdecl 入口共用。 */
ENTRY void* __fastcall vc8FastMalloc(Size size) {
    return vc8__malloc_crt(size);
}
ENTRY void* __fastcall vc8FastCalloc(Size count,Size size) {
    return vc8__calloc_crt(count,size);
}
ENTRY void* __fastcall vc8FastRealloc(void* block,Size size) {
    return vc8__realloc_crt(block,size);
}
#endif

#ifdef _WIN64
/* 初始化時填入現有小物件配置常式及各版 CRT 的回退位址。 */
#define HEAP_ENTRY(tag, name) ENTRY __attribute__((section(".text$heap"), aligned(16))) const unsigned char tag##_##name[384] = {0xcc};
#else
#define HEAP_ENTRY(tag, name)
#endif
#define NEW_HANDLER_ENTRY(tag, i) \
    ENTRY NewHandler __cdecl tag##__set_new_handler(NewHandler next) {return __atomic_exchange_n(new_handlers+i,next,__ATOMIC_SEQ_CST);} \
    ENTRY NewHandler __cdecl tag##_clear_new_handler(int unused) {(void)unused;return tag##__set_new_handler(0);} \
    ENTRY NewHandler __cdecl tag##__query_new_handler(void) {return __atomic_load_n(new_handlers+i,__ATOMIC_ACQUIRE);} \
    ENTRY int __cdecl tag##__callnewh(Size size) {NewHandler h=tag##__query_new_handler();return h && h(size)!=0;} \
    ENTRY int __cdecl tag##__query_new_mode(void) {return __atomic_load_n(new_modes+i,__ATOMIC_ACQUIRE);} \
    ENTRY int __cdecl tag##__set_new_mode(int next) { \
        if ((unsigned)next<=1) return __atomic_exchange_n(new_modes+i,next,__ATOMIC_SEQ_CST); \
        _invalid_parameter_noinfo();_set_errno(22);return -1; \
    }
#define CRT_ALLOCATION_PROVIDER(tag, module, i) NEW_HANDLER_ENTRY(tag,i) \
    HEAP_ENTRY(tag,malloc) HEAP_ENTRY(tag,_aligned_malloc)
#ifndef _WIN64
#define CRT_ALLOCATION_DEBUG CRT_ALLOCATION_PROVIDER
#endif
#include "crt_allocation_providers.inc"
#undef CRT_ALLOCATION_DEBUG
#undef CRT_ALLOCATION_PROVIDER
#undef HEAP_ENTRY
#ifdef __i386__
NEW_HANDLER_ENTRY(vc7,7)
NEW_HANDLER_ENTRY(vc71,8)
#endif
#undef NEW_HANDLER_ENTRY

#ifndef _WIN64
#include "guest_crt_debug_report.inc"
#include "guest_crt_debug_heap.inc"
#endif

static int invalid_amblksiz(void) {
    _set_errno(22);
    _invalid_parameter_noinfo();
    return 22;
}
static int get_amblksiz(unsigned* cell, Size* output) {
    if (!output) return invalid_amblksiz();
    *output = __atomic_load_n(cell, __ATOMIC_RELAXED);
    return 0;
}
static int set_amblksiz(unsigned* cell, Size value) {
    if (!value || value != (unsigned)value) return invalid_amblksiz();
    __atomic_store_n(cell, (unsigned)value, __ATOMIC_RELAXED);
    return 0;
}
#define CRT_AMBLKSIZ_POINTER(tag, module) \
    ENTRY unsigned tag##__amblksiz = 16; \
    ENTRY unsigned* __cdecl tag##___p__amblksiz(void) { return &tag##__amblksiz; }
#define CRT_AMBLKSIZ_CHECKED(tag, module) \
    CRT_AMBLKSIZ_POINTER(tag, module) \
    ENTRY int __cdecl tag##__get_amblksiz(Size* output) { return get_amblksiz(&tag##__amblksiz, output); } \
    ENTRY int __cdecl tag##__set_amblksiz(Size value) { return set_amblksiz(&tag##__amblksiz, value); }
#include "crt_amblksiz_providers.inc"
#undef CRT_AMBLKSIZ_CHECKED
#undef CRT_AMBLKSIZ_POINTER

static unsigned set_format(unsigned* cell,unsigned value) {
    if(value<=1)return __atomic_exchange_n(cell,value,__ATOMIC_ACQ_REL);
    const unsigned old=__atomic_load_n(cell,__ATOMIC_ACQUIRE);
    _set_errno(22);
    _invalid_parameter_noinfo();
    return old;
}
static Options options(unsigned index) {
    return x64arm_crt_output_options(__atomic_load_n(output_flags+index,__ATOMIC_ACQUIRE));
}

/* 宣告一次每種真正的 cdecl 形狀。變動參數與 va_list 入口送到同一個 v 核心。 */
#define ARGS(...) __VA_ARGS__
#define PAIR(tag, name, vname, params, last, call) \
    ENTRY int __cdecl tag##_##vname(ARGS params,va_list args) {return call;} \
    ENTRY int __cdecl tag##_##name(ARGS params,...) {va_list args;va_start(args,last);int n=(call);va_end(args);return n;}
#define BUFFER(tag, index, name, vname, target, flags) \
    PAIR(tag,name,vname,(void* out,Size capacity,const void* fmt),fmt, \
         target(options(index)|(flags),out,capacity,fmt,0,args))
#define LIMIT_BUFFER(tag, index, name, vname, target) \
    PAIR(tag,name,vname,(void* out,Size capacity,Size limit,const void* fmt),fmt, \
         target(options(index),out,capacity,limit,fmt,0,args))
#define COUNT(tag, index, name, vname, target) \
    PAIR(tag,name,vname,(const void* fmt),fmt,target(options(index)|2U,0,0,fmt,0,args))
#define CRT_FORMAT_PROVIDER(tag, module, index) \
    ENTRY unsigned __cdecl tag##__get_output_format(void) {return __atomic_load_n(output_flags+index,__ATOMIC_ACQUIRE);} \
    ENTRY unsigned __cdecl tag##__set_output_format(unsigned v) {return set_format(output_flags+index,v);} \
    PAIR(tag,sprintf,vsprintf,(void* out,const void* fmt),fmt, \
         __stdio_common_vsprintf(options(index),out,(Size)-1,fmt,0,args)) \
    BUFFER(tag,index,snprintf,vsnprintf,__stdio_common_vsprintf,2U) \
    BUFFER(tag,index,_snprintf,_vsnprintf,__stdio_common_vsprintf,1U) \
    BUFFER(tag,index,_snwprintf,_vsnwprintf,__stdio_common_vswprintf,1U) \
    BUFFER(tag,index,sprintf_s,vsprintf_s,__stdio_common_vsprintf_s,0U) \
    BUFFER(tag,index,swprintf_s,vswprintf_s,__stdio_common_vswprintf_s,0U) \
    LIMIT_BUFFER(tag,index,_snprintf_s,_vsnprintf_s,__stdio_common_vsnprintf_s) \
    LIMIT_BUFFER(tag,index,_snwprintf_s,_vsnwprintf_s,__stdio_common_vsnwprintf_s) \
    COUNT(tag,index,_scprintf,_vscprintf,__stdio_common_vsprintf) \
    COUNT(tag,index,_scwprintf,_vscwprintf,__stdio_common_vswprintf)
#include "crt_output_format_providers.inc"
