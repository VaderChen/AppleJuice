/* CRT 線性搜尋的兩種比較器都以客體 cdecl 呼叫。有效輸入留在客體，
   驗證失敗時透過同一個 CRT 更新 errno 並執行目前的無效參數處理器。 */
typedef __SIZE_TYPE__ Size;
typedef int (__cdecl *Compare)(const void*, const void*);
typedef int (__cdecl *CompareWithContext)(void*, const void*, const void*);

__declspec(dllimport) void* __cdecl memcpy(void*, const void*, Size);
__declspec(dllimport) int __cdecl _set_errno(int);
__declspec(dllimport) void __cdecl _invalid_parameter_noinfo(void);

static void* search(const void* key, const void* base, unsigned* count, Size width,
                    Compare plain, CompareWithContext contextual, void* context, int append) {
    if (!key || !count || (!base && (append || *count)) || !width || (!plain && !contextual)) {
        _set_errno(22);
        _invalid_parameter_noinfo();
        return 0;
    }
    unsigned remaining = *count;
    unsigned char* element = (unsigned char*)base;
    while (remaining--) {
        const int order = contextual ? contextual(context, key, element) : plain(key, element);
        if (!order) return element;
        element += width;
    }
    if (!append) return 0;
    memcpy(element, key, width);
    ++*count;
    return element;
}

#define ENTRY __declspec(dllexport)
__declspec(dllimport) void __cdecl free(void*);

/* VC8～VC12 的靜態入口由呼叫端清理參數，Win32 成員則從 ECX 取 this。
   快取與宿主第一次反修飾、模組卸載時使用的客體欄位相同。 */
typedef struct { void* vtable; const char* cached; } LegacyTypeInfo;
typedef const char* (__cdecl *TypeInfoName)(LegacyTypeInfo*, void*);
typedef void (__cdecl *TypeInfoDestroy)(LegacyTypeInfo*);
typedef struct { TypeInfoName name; TypeInfoDestroy destroy; } TypeInfoServices;
ENTRY __attribute__((section(".rdata$typeinfo"))) const volatile TypeInfoServices typeInfoServices = {0, 0};
ENTRY const char* __cdecl typeInfoName(LegacyTypeInfo* type, void* root) {
    const char* name = __atomic_load_n(&type->cached, __ATOMIC_ACQUIRE);
    return name ? name : typeInfoServices.name(type, root);
}
ENTRY void __cdecl typeInfoDestroy(LegacyTypeInfo* type) {
    if (__atomic_load_n(&type->cached, __ATOMIC_ACQUIRE)) typeInfoServices.destroy(type);
}
#ifdef __i386__
#define TYPEINFO_MEMBER __attribute__((thiscall))
#else
#define TYPEINFO_MEMBER
#endif
ENTRY const char* TYPEINFO_MEMBER typeInfoMemberName(LegacyTypeInfo* type, void* root) {
    return typeInfoName(type, root);
}
ENTRY const char* TYPEINFO_MEMBER typeInfoMemberNameNoRoot(LegacyTypeInfo* type) {
    return typeInfoName(type, 0);
}
ENTRY void* TYPEINFO_MEMBER typeInfoMemberDestroy(LegacyTypeInfo* type) {
    typeInfoDestroy(type);
    return type;
}

/* _malloca 在資料前保留兩個指標寬度，第一個 DWORD 指定配置來源。 */
ENTRY void __cdecl frameFreea(void* data) {
    if (!data) return;
    unsigned char* block = (unsigned char*)data - 2 * sizeof(void*);
    if (*(const unsigned*)block == 0xdddd) free(block);
}

ENTRY void* __cdecl _lfind(const void* key, const void* base, unsigned* count, unsigned width, Compare cmp) {
    return search(key, base, count, width, cmp, 0, 0, 0);
}
ENTRY void* __cdecl _lsearch(const void* key, void* base, unsigned* count, unsigned width, Compare cmp) {
    return search(key, base, count, width, cmp, 0, 0, 1);
}
ENTRY void* __cdecl _lfind_s(const void* key, const void* base, unsigned* count, Size width, CompareWithContext cmp, void* context) {
    return search(key, base, count, width, 0, cmp, context, 0);
}
ENTRY void* __cdecl _lsearch_s(const void* key, void* base, unsigned* count, Size width, CompareWithContext cmp, void* context) {
    return search(key, base, count, width, 0, cmp, context, 1);
}

#ifdef __i386__
/* 舊 CRT 的空類別沒有成員解構副作用。陣列指標前有一個元素計數槽。 */
ENTRY __attribute__((thiscall)) void* trivialScalarDelete(void* object,unsigned flags) {
    if (flags & 1) free(object);
    return object;
}
ENTRY __attribute__((thiscall)) void* trivialVectorDelete(void* object,unsigned flags) {
    void* storage = flags & 2 ? (Size*)object - 1 : object;
    return trivialScalarDelete(storage,flags);
}
/* Win32 編譯器以 EAX 傳入處理常式。將原返回位址的槽改作 SavedEBP，
   傳回後 ESP 指向 registration，EAX 保留繼續執行位址，旗標維持原值。 */
ENTRY __attribute__((naked)) void frameEhProlog(void) {
    __asm__("pushl $-1\n\t"
            "pushl %eax\n\t"
            "pushl %fs:0\n\t"
            "movl 12(%esp),%eax\n\t"
            "movl %esp,%fs:0\n\t"
            "movl %ebp,12(%esp)\n\t"
            "leal 12(%esp),%ebp\n\t"
            "pushl %eax\n\t"
            "ret");
}
#endif

#include "guest_crt_frame_info.inc"
#include "guest_crt_fpieee.inc"
#include "guest_crt_catch_object.inc"
#include "guest_crt_exception_filter.inc"
#include "guest_crt_seh_unwind.inc"

#ifdef __i386__
/* Win32 編譯器在呼叫前比較預期與實際 ESP。成功路徑保留全部旗標，
   失敗路徑建立可由偵錯器觀察的框架，續行後還原保存的暫存器。 */
ENTRY __attribute__((naked)) void frameCheckEsp(void) {
    __asm__("jz 1f\n\tpushl %ebp\n\tmovl %esp,%ebp\n\tsubl $0,%esp\n\t"
            "pushl %eax\n\tpushl %edx\n\tpushl %ebx\n\tpushl %esi\n\tpushl %edi\n\t"
            "int3\n\tpopl %edi\n\tpopl %esi\n\tpopl %ebx\n\tpopl %edx\n\tpopl %eax\n\t"
            "leave\n1: ret");
}
#endif
ENTRY __attribute__((naked)) void frameGsFastFail(void) {
    __asm__(
#ifdef _WIN64
        "movq %rcx,8(%rsp)\n\t"
#endif
        "movl $2,%ecx\n\tint $0x29");
}
/* PPL 未觀察的例外使用 FAST_FAIL_INVALID_ARG，直接由客體中斷終止程序。 */
ENTRY __attribute__((naked)) void frameInvalidArgFastFail(void) {
    __asm__("movl $5,%ecx\n\tint $0x29");
}
/* 每版 CRT 具有自己的靜態失敗報告。初值使連結器把空間放在已映射的可寫資料節。 */
ENTRY __attribute__((aligned(16))) unsigned char frameGsReports[6][1536]={{1}};
