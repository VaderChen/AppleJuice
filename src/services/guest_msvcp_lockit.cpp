#define EXPORT extern "C" __declspec(dllexport)
#if defined(__i386__)
#define MEMBER __attribute__((thiscall))
#else
#define MEMBER
#endif
// 各 DLL 的鎖區位於客體可寫資料頁。InitOnce、CriticalSection 及 CRT locale 鎖均沿用引擎既有的原生或宿主路徑。
struct StlLockBank {
    void* once;
    alignas(void*) unsigned char locks[8][sizeof(void*)==4?24:40];
};
extern "C" { __declspec(dllexport) StlLockBank guest_stl_lock_banks[6]; }
using InitLockBank = int (__stdcall *)(void*,void*,void**);
extern "C" __declspec(dllimport) int __stdcall InitOnceExecuteOnce(void*,InitLockBank,void*,void**);
extern "C" __declspec(dllimport) void __stdcall InitializeCriticalSection(void*);
extern "C" __declspec(dllimport) void __stdcall DeleteCriticalSection(void*);
extern "C" __declspec(dllimport) void __stdcall InitOnceInitialize(void*);
extern "C" __declspec(dllimport) void __stdcall AcquireSRWLockExclusive(void*);
extern "C" __declspec(dllimport) void __stdcall ReleaseSRWLockExclusive(void*);
extern "C" __declspec(dllimport) void __stdcall EnterCriticalSection(void*);
extern "C" __declspec(dllimport) void __stdcall LeaveCriticalSection(void*);
extern "C" __declspec(dllimport) unsigned __stdcall GetLastError();
extern "C" __declspec(dllimport) void __stdcall SetLastError(unsigned);
extern "C" __declspec(dllimport) void __cdecl _lock_locales();
extern "C" __declspec(dllimport) void __cdecl _unlock_locales();

#include "guest_msvcp_tss.inc"
#include "guest_msvcp_atexit.inc"

EXPORT const __UINTPTR_TYPE__ guest_legacy_once_slow{};
EXPORT void __cdecl guest_legacy_once(const volatile unsigned* flag,void (__cdecl *callback)()){
    // VC8～VC12 使用 32 位元旗標，2 代表客體已發布初始化結果。
    if(__atomic_load_n(flag,__ATOMIC_ACQUIRE)==2)return;
    using Slow=void (__cdecl *)(const volatile unsigned*,void (__cdecl *)());
    const auto target=*static_cast<const volatile __UINTPTR_TYPE__*>(&guest_legacy_once_slow);
    reinterpret_cast<Slow>(target)(flag,callback);
}

static int __stdcall initialize_lock_bank(void*,void* data,void**){
    auto* bank=static_cast<StlLockBank*>(data);
    for(auto& lock:bank->locks)InitializeCriticalSection(lock);
    return 1;
}
// VC6、VC7、VC7.1、VC8 與 VC9 各有自己的鎖區。VC10 起沿用宿主已共用的鎖區。
enum class LockBank {Modern,Vc6,Vc7,Vc71,Vc8,Vc9};
template<LockBank bank> static void change_stl_lock(unsigned kind,bool enter,bool locale=false){
    const auto saved=GetLastError();
    // 舊版 _Locinfo 在整個物件生命週期持有目前 CRT 的 locale 鎖。
    // 其內嵌 _Lockit 必須與客體直接取得的第零類鎖互斥。
    if(locale || (bank!=LockBank::Modern && bank!=LockBank::Vc6 && kind==0)){
        if(enter)_lock_locales();else _unlock_locales();
    }else{
        auto& state=guest_stl_lock_banks[static_cast<unsigned>(bank)];
        InitOnceExecuteOnce(&state.once,initialize_lock_bank,&state,nullptr);
        if(enter)EnterCriticalSection(state.locks[kind]);else LeaveCriticalSection(state.locks[kind]);
    }
    SetLastError(saved);
}
// 每個原生 CRT 有自己的同步旗標；各版 _Lockit 也能取得這裡使用的串流鎖。
EXPORT const volatile __UINTPTR_TYPE__ ios_sync_cells[9]={};
template<LockBank bank,unsigned row> static unsigned char exchange_stdio(unsigned char next){
    constexpr unsigned stream_lock=bank==LockBank::Vc6?0:2;
    auto* cell=reinterpret_cast<volatile unsigned char*>(ios_sync_cells[row]);
    change_stl_lock<bank>(stream_lock,true);
    const bool previous=*cell!=0;
    *cell=next!=0;
    change_stl_lock<bank>(stream_lock,false);
    return previous;
}
using StdioExchange=unsigned char (__cdecl *)(unsigned char);
EXPORT const StdioExchange ios_sync_routines[]={
    exchange_stdio<LockBank::Vc6,0>,
#if defined(__i386__)
    exchange_stdio<LockBank::Vc7,1>,exchange_stdio<LockBank::Vc71,2>,
#else
    nullptr,nullptr,
#endif
    exchange_stdio<LockBank::Vc8,3>,exchange_stdio<LockBank::Vc9,4>,
    exchange_stdio<LockBank::Modern,5>,exchange_stdio<LockBank::Modern,6>,
    exchange_stdio<LockBank::Modern,7>,exchange_stdio<LockBank::Modern,8>
};

template<LockBank bank> static void member_lock(int* self,unsigned kind,bool enter){
    if constexpr(bank==LockBank::Vc6){
        change_stl_lock<bank>(0,enter);
    }else{
        if(enter)*self=static_cast<int>(kind);else kind=static_cast<unsigned>(*self);
        if(kind<8)change_stl_lock<bank>(kind,enter,bank==LockBank::Modern && kind==0);
    }
}

#define LOCKIT_MEMBER(tag,bank) \
    EXPORT void* MEMBER guest_lockit_##tag##_construct(int* self){member_lock<LockBank::bank>(self,0,true);return self;} \
    EXPORT void MEMBER guest_lockit_##tag##_destroy(int* self){member_lock<LockBank::bank>(self,0,false);}
#define LOCKIT_KIND(tag,bank) \
    EXPORT void* MEMBER guest_lockit_##tag##_construct_kind(int* self,unsigned kind){member_lock<LockBank::bank>(self,kind,true);return self;}
LOCKIT_MEMBER(vc6,Vc6)
EXPORT void* MEMBER guest_lockit_vc6_assign(void* self,const void*){return self;}
LOCKIT_MEMBER(vc7,Vc7) LOCKIT_KIND(vc7,Vc7)
LOCKIT_MEMBER(vc71,Vc71) LOCKIT_KIND(vc71,Vc71)
LOCKIT_MEMBER(vc8,Vc8) LOCKIT_KIND(vc8,Vc8)
LOCKIT_MEMBER(vc9,Vc9) LOCKIT_KIND(vc9,Vc9)
LOCKIT_MEMBER(modern,Modern) LOCKIT_KIND(modern,Modern)
#undef LOCKIT_KIND
#undef LOCKIT_MEMBER

// VC14 的靜態無參數建構鎖住第零個 mutex；只有以種類傳入的 locale 鎖會走 CRT。
template<LockBank bank> static void static_default(int* self){
    if constexpr(bank!=LockBank::Modern)*self=0;
    change_stl_lock<bank>(0,true);
}
template<LockBank bank> static void static_object(int* self,unsigned kind){
    if constexpr(bank==LockBank::Modern){
        if(!kind){change_stl_lock<bank>(0,true,true);return;}
    }
    *self=static_cast<int>(kind&7);
    change_stl_lock<bank>(kind&7,true);
}
#define LOCKIT_STATIC(tag,bank) \
    EXPORT void guest_lockit_##tag##_default_object(int* self){static_default<LockBank::bank>(self);} \
    EXPORT void guest_lockit_##tag##_enter_object(int* self,unsigned kind){static_object<LockBank::bank>(self,kind);} \
    EXPORT void guest_lockit_##tag##_leave_object(const int* self){change_stl_lock<LockBank::bank>(static_cast<unsigned>(*self)&7,false);} \
    EXPORT void guest_lockit_##tag##_enter(unsigned kind){change_stl_lock<LockBank::bank>(kind&7,true,LockBank::bank==LockBank::Modern && kind==0);} \
    EXPORT void guest_lockit_##tag##_leave(unsigned kind){change_stl_lock<LockBank::bank>(kind&7,false,LockBank::bank==LockBank::Modern && kind==0);}
LOCKIT_STATIC(vc8,Vc8)
LOCKIT_STATIC(vc9,Vc9)
LOCKIT_STATIC(modern,Modern)
#undef LOCKIT_STATIC

// DLL 載入時的靜態 _Init_locks 持有一份所有權，balance 記錄相對於這份所有權的增減。
// 同一個鎖區的初始化、最後一次解構與再建構必須依序完成。
struct Lifetime {void* gate; unsigned balance;};
static Lifetime lifetimes[6];
template<LockBank group> static void change_lifetime(bool retain){
    const unsigned index=static_cast<unsigned>(group);
    auto& life=lifetimes[index];
    auto& bank=guest_stl_lock_banks[index];
    const unsigned saved=GetLastError();
    AcquireSRWLockExclusive(&life.gate);
    if(retain){
        ++life.balance;
        InitOnceExecuteOnce(&bank.once,initialize_lock_bank,&bank,nullptr);
    }else if(--life.balance==~0u && bank.once){
        for(auto& lock:bank.locks)DeleteCriticalSection(lock);
        InitOnceInitialize(&bank.once);
    }
    ReleaseSRWLockExclusive(&life.gate);
    SetLastError(saved);
}
#define LOCKIT_LIFETIME(tag,bank) \
    EXPORT void* MEMBER guest_lockit_##tag##_init_construct(void* self){change_lifetime<LockBank::bank>(true);return self;} \
    EXPORT void MEMBER guest_lockit_##tag##_init_destroy(void*){change_lifetime<LockBank::bank>(false);} \
    EXPORT void guest_lockit_##tag##_init_retain(void*){change_lifetime<LockBank::bank>(true);} \
    EXPORT void guest_lockit_##tag##_init_release(void*){change_lifetime<LockBank::bank>(false);}
LOCKIT_LIFETIME(vc8,Vc8)
LOCKIT_LIFETIME(vc9,Vc9)
LOCKIT_LIFETIME(modern,Modern)
#undef LOCKIT_LIFETIME
// _Init_locks 沒有實例欄位；賦值回傳目的物件，鎖區生命週期由建構與解構管理。
EXPORT void* MEMBER guest_lockit_init_assign(void* self,const void*){return self;}

#include "guest_msvcp_ctype.inc"
#include "guest_msvcp_num_put.inc"
#include "guest_msvcp_num_output.inc"
#include "guest_msvcp_num_get.inc"

#include "msvcp_ios_access.hpp"
namespace streamsize_manip {
using Size=__SIZE_TYPE__;using x64arm::msvcp_ios::Accessor;
// iomanip 的串流計數在舊版 x86 是 int，自 VC10 起兩架構皆保存完整 64 位元值。
template<class Count> struct StreamManipulator {void (__cdecl *apply)(Size,Count);Count value;};
template<unsigned version,class Count,Accessor op>
static void __cdecl apply_count(Size stream,Count value){
    constexpr x64arm::msvcp_ios::Layout layout{sizeof(Size),version};
    constexpr bool precision=op==Accessor::ExchangePrecision;
    if constexpr(precision && version==60 && sizeof(Count)==8)value=static_cast<Count>(static_cast<int>(value));
    *reinterpret_cast<Count*>(stream+(precision?layout.precision():layout.width()))=value;
}
template<unsigned version,class Count,Accessor op>
static StreamManipulator<Count>* make_count(StreamManipulator<Count>* out,Count value){
    out->apply=apply_count<version,Count,op>;out->value=value;return out;
}
using x64arm::msvcp_ios::FlagManip;
template<unsigned version,FlagManip op>
static void __cdecl apply_flag(Size stream,int value){
    constexpr x64arm::msvcp_ios::Layout layout{sizeof(Size),version};
    auto& flags=*reinterpret_cast<unsigned*>(stream+layout.flags());
    flags=x64arm::msvcp_ios::apply_flags(layout,op,flags,static_cast<unsigned>(value));
}
template<unsigned version,FlagManip op>
static StreamManipulator<int>* make_flag(StreamManipulator<int>* out,int value){
    out->apply=apply_flag<version,op>;out->value=value;return out;
}
#define COUNT_MANIPULATORS(v,T) \
    EXPORT StreamManipulator<int>* guest_setbase##v(StreamManipulator<int>* out,int n){return make_flag<v,FlagManip::Base>(out,n);} \
    EXPORT StreamManipulator<int>* guest_setflags##v(StreamManipulator<int>* out,int n){return make_flag<v,FlagManip::Set>(out,n);} \
    EXPORT StreamManipulator<int>* guest_resetflags##v(StreamManipulator<int>* out,int n){return make_flag<v,FlagManip::Reset>(out,n);} \
    EXPORT StreamManipulator<T>* guest_width##v(StreamManipulator<T>* out,T n){return make_count<v,T,Accessor::ExchangeWidth>(out,n);} \
    EXPORT StreamManipulator<T>* guest_precision##v(StreamManipulator<T>* out,T n){return make_count<v,T,Accessor::ExchangePrecision>(out,n);}
COUNT_MANIPULATORS(60,__INTPTR_TYPE__)
COUNT_MANIPULATORS(90,__INTPTR_TYPE__)
COUNT_MANIPULATORS(100,long long)
#undef COUNT_MANIPULATORS
}

// _Mutex 物件的第一個指標由建構子配置。共用 kernel32 的臨界區段才能與其他進入方式交互鎖定。
// stdext 的 cdecl 入口直接接受 CRITICAL_SECTION 把手。
EXPORT void enter_cs(void* section){EnterCriticalSection(section);}
EXPORT void leave_cs(void* section){LeaveCriticalSection(section);}
EXPORT void* MEMBER guest_mutex_uninitialized(void* self,int){return self;}
EXPORT void MEMBER guest_mutex_enter(void** self){EnterCriticalSection(*self);}
EXPORT void MEMBER guest_mutex_leave(void** self){LeaveCriticalSection(*self);}
EXPORT void __cdecl guest_mutex_enter_static(void** self){EnterCriticalSection(*self);}
EXPORT void __cdecl guest_mutex_leave_static(void** self){LeaveCriticalSection(*self);}
