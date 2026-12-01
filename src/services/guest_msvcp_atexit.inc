extern "C" __declspec(dllimport) void* __stdcall EncodePointer(void*);
extern "C" __declspec(dllimport) void* __stdcall DecodePointer(void*);
extern "C" __declspec(dllimport) __attribute__((noreturn)) void __cdecl abort();

namespace {
using StlExitFunction=void (__cdecl*)();
struct StlExitList {
    void* lock;
    unsigned used;
    void* callbacks[10];
};
void register_stl_exit(StlExitList& table,StlExitFunction function){
    void* encoded=EncodePointer(reinterpret_cast<void*>(function));
    AcquireSRWLockExclusive(&table.lock);
    if(table.used==sizeof table.callbacks/sizeof *table.callbacks){
        ReleaseSRWLockExclusive(&table.lock);
        abort();
    }
    table.callbacks[table.used++]=encoded;
    ReleaseSRWLockExclusive(&table.lock);
}
void drain_stl_exit(StlExitList& table){
    for(;;){
        AcquireSRWLockExclusive(&table.lock);
        if(!table.used){ReleaseSRWLockExclusive(&table.lock);return;}
        void* encoded=table.callbacks[--table.used];
        table.callbacks[table.used]=nullptr;
        ReleaseSRWLockExclusive(&table.lock);
        // 回呼可再登記，下一圈立即依後進先出順序取得。
        if(auto fn=reinterpret_cast<StlExitFunction>(DecodePointer(encoded)))fn();
    }
}
}
#define STL_ATEXIT(tag,dll,legacy) \
    static StlExitList tag##_exits; \
    EXPORT void __cdecl tag##_register_exit(StlExitFunction fn){register_stl_exit(tag##_exits,fn);} \
    EXPORT int __stdcall tag##_module_main(void*,unsigned reason,void*){ \
        if(!reason)drain_stl_exit(tag##_exits); \
        return 1; \
    }
#include "msvcp_atexit_providers.inc"
#undef STL_ATEXIT
