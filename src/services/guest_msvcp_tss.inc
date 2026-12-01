#include "guest_tls_layout.h"

extern "C" __declspec(dllimport) unsigned __stdcall TlsAlloc();
extern "C" __declspec(dllimport) int __stdcall TlsFree(unsigned);
extern "C" __declspec(dllimport) void* __stdcall TlsGetValue(unsigned);
extern "C" __declspec(dllimport) int __stdcall TlsSetValue(unsigned,void*);
extern "C" __declspec(dllimport) void __stdcall AcquireSRWLockShared(void*);
extern "C" __declspec(dllimport) void __stdcall ReleaseSRWLockShared(void*);

namespace stl_tss {
using Destructor=void (__cdecl *)(void*);
struct Key {Destructor destroy; bool used;};
static Key keys[X64ARM_TLS_SLOTS];
static void* lock;
enum Result {Success=0,NoMemory=1,Error=4};
}

// 各版本取得獨立的 Win32 TLS 槽。纖程切換不改變值，刪鍵不呼叫解構子。
extern "C" {__declspec(dllexport) unsigned guest_stl_tss_limit;}

EXPORT int __cdecl _Tss_create(int* output,stl_tss::Destructor destroy){
    using namespace stl_tss;
    if(!output)return Error;
    const auto saved=GetLastError();
    AcquireSRWLockExclusive(&lock);
    const auto index=TlsAlloc();
    const bool allocated=index<X64ARM_TLS_SLOTS;
    if(allocated){
        keys[index]={destroy,true};
        if(guest_stl_tss_limit<=index)guest_stl_tss_limit=index+1;
        *output=static_cast<int>(index);
    }
    ReleaseSRWLockExclusive(&lock);
    SetLastError(saved);
    return allocated?Success:NoMemory;
}

EXPORT int __cdecl _Tss_delete(unsigned index){
    using namespace stl_tss;
    const auto saved=GetLastError();
    AcquireSRWLockExclusive(&lock);
    const bool released=index<guest_stl_tss_limit && keys[index].used && TlsFree(index);
    if(released){
        keys[index]={};
        while(guest_stl_tss_limit && !keys[guest_stl_tss_limit-1].used)--guest_stl_tss_limit;
    }
    ReleaseSRWLockExclusive(&lock);
    SetLastError(saved);
    return released?Success:Error;
}

EXPORT void* __cdecl _Tss_get(unsigned index){
    using namespace stl_tss;
    const auto saved=GetLastError();
    AcquireSRWLockShared(&lock);
    void* value=index<guest_stl_tss_limit && keys[index].used?TlsGetValue(index):nullptr;
    ReleaseSRWLockShared(&lock);
    SetLastError(saved);
    return value;
}

EXPORT int __cdecl _Tss_set(unsigned index,void* value){
    using namespace stl_tss;
    const auto saved=GetLastError();
    AcquireSRWLockShared(&lock);
    const bool stored=index<guest_stl_tss_limit && keys[index].used && TlsSetValue(index,value);
    ReleaseSRWLockShared(&lock);
    SetLastError(saved);
    return stored?Success:Error;
}

EXPORT void __cdecl guest_stl_tss_destroy(){
    using namespace stl_tss;
    const auto saved=GetLastError();
    // VC11／VC12 允許回呼重新設值，最多巡訪四輪。呼叫前清空該鍵並釋鎖，
    // 讓解構子能查詢其他值、建立／刪除鍵，或將自己的下一個值寫回。
    for(unsigned pass=0;pass<4;++pass){
        bool invoked=false;
        for(unsigned index=0;;++index){
            AcquireSRWLockShared(&lock);
            if(index>=guest_stl_tss_limit){ReleaseSRWLockShared(&lock);break;}
            const auto destroy=keys[index].destroy;
            void* value=destroy?TlsGetValue(index):nullptr;
            if(value)TlsSetValue(index,nullptr);
            ReleaseSRWLockShared(&lock);
            if(value){SetLastError(saved);destroy(value);invoked=true;}
        }
        if(!invoked)break;
    }
    SetLastError(saved);
}
