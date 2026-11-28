#define EXPORT extern "C" __declspec(dllexport)
#ifdef __i386__
#define MEMBER __attribute__((thiscall))
#else
#define MEMBER
#endif
using Size=__SIZE_TYPE__;
using Address=__UINTPTR_TYPE__;
#include "msvcp_classic_lookup.hpp"
#include "msvcp_filebuf_codecvt.hpp"
namespace {
struct ClassicContext {Address current,classic_object,classic_cell,initialize,enter,leave;};
struct FacetLookupMemory {
    using Word=Address;
    static void put_pointer(Word p,Word value){*reinterpret_cast<Word*>(p)=value;}
    static void put_count(Word p,unsigned value){*reinterpret_cast<unsigned*>(p)=value;}
    static Word pointer(Word p){return *reinterpret_cast<const Word*>(p);}
    static int count(Word p){return *reinterpret_cast<const int*>(p);}
    static unsigned byte(Word p){return *reinterpret_cast<const unsigned char*>(p);}
};
}
EXPORT __attribute__((section(".rdata"))) const volatile ClassicContext classic_contexts[5]{};
namespace {
template<unsigned Row> static Address ready_locale(){
    const auto& ctx=classic_contexts[Row];
    if constexpr(Row!=0){
        if(const auto current=__atomic_load_n(reinterpret_cast<const Address*>(ctx.current),__ATOMIC_ACQUIRE))return current;
    }
    return reinterpret_cast<Address (__cdecl *)()>(ctx.initialize)();
}
template<unsigned Row> static Address lookup_locale(Address self,Size id,bool fallback){
    const auto& ctx=classic_contexts[Row];
    unsigned lock_object=0;
    using Lock=void (MEMBER *)(unsigned*);
    if constexpr(Row==0)reinterpret_cast<Lock>(ctx.enter)(&lock_object);
    const auto result=x64arm::msvcp_classic::find_facet(FacetLookupMemory{},self,id,ctx.current,sizeof(Address),fallback);
    if constexpr(Row==0)reinterpret_cast<Lock>(ctx.leave)(&lock_object);
    return result;
}
}
#define CLASSIC_ROUTINES(ver,row) \
    EXPORT Address __cdecl locale_init##ver(){return ready_locale<row>();} \
    EXPORT Address __cdecl locale_classic##ver(){ready_locale<row>();return classic_contexts[row].classic_object;}
#define FIND_ROUTINE(ver,row) \
    EXPORT Address MEMBER locale_find##ver(Address self,Size id){return lookup_locale<row>(self,id,true);}
#define GLOBAL_ROUTINES(ver,row) \
    EXPORT Address __cdecl locale_current##ver(){return FacetLookupMemory::pointer(classic_contexts[row].current);} \
    EXPORT Address __cdecl locale_classic_cell##ver(){return classic_contexts[row].classic_cell;}
CLASSIC_ROUTINES(60,0) CLASSIC_ROUTINES(70,1) CLASSIC_ROUTINES(71,2) CLASSIC_ROUTINES(80,3) CLASSIC_ROUTINES(90,4)
EXPORT Address MEMBER locale_find60(Address self,Size id,bool fallback){return lookup_locale<0>(self,id,fallback);}
FIND_ROUTINE(70,1) FIND_ROUTINE(71,2) FIND_ROUTINE(80,3) FIND_ROUTINE(90,4)
GLOBAL_ROUTINES(80,3) GLOBAL_ROUTINES(90,4)
#undef GLOBAL_ROUTINES
#undef FIND_ROUTINE
#undef CLASSIC_ROUTINES

// category 及已存在的 facet 不需要宿主。首次建立時保留該 CRT 版本的參數數量。
EXPORT __attribute__((section(".rdata"))) const volatile Address ctype_factories[5][3]{};
EXPORT Size __cdecl ctype_category60(){return 2;}
#define CTYPE_CATEGORY1(ver,row,tag,col) \
    EXPORT Size __cdecl ctype_category##ver##tag(Address *out){ \
        if(!out || *out)return 2; \
        return reinterpret_cast<Size (__cdecl *)(Address*)>(ctype_factories[row][col])(out);}
#define CTYPE_CATEGORY2(ver,row,tag,col) \
    EXPORT Size __cdecl ctype_category##ver##tag(Address *out,Address loc){ \
        if(!out || *out)return 2; \
        return reinterpret_cast<Size (__cdecl *)(Address*,Address)>(ctype_factories[row][col])(out,loc);}
#define CTYPE_THREE(fn,ver,row) fn(ver,row,d,0) fn(ver,row,g,1) fn(ver,row,w,2)
CTYPE_THREE(CTYPE_CATEGORY1,70,0) CTYPE_THREE(CTYPE_CATEGORY1,71,1) CTYPE_THREE(CTYPE_CATEGORY1,80,2)
CTYPE_THREE(CTYPE_CATEGORY2,90,3) CTYPE_THREE(CTYPE_CATEGORY2,100,4)
#undef CTYPE_THREE
#undef CTYPE_CATEGORY2
#undef CTYPE_CATEGORY1

// VC6 的 wchar_t 特化在轉換時採用當下 CRT 的 btowc／wctob，物件沒有內嵌 _Cvtvec。
EXPORT __attribute__((section(".rdata"))) const volatile Address ctype60_conversions[2]{};
static unsigned short widen60(char c){
    return reinterpret_cast<unsigned short (__cdecl *)(int)>(ctype60_conversions[0])(c);
}
static char narrow60(unsigned short c){
    return static_cast<char>(reinterpret_cast<int (__cdecl *)(unsigned short)>(ctype60_conversions[1])(c));
}
EXPORT unsigned short MEMBER ctype60_do_widen(void*,char c){return widen60(c);}
EXPORT char MEMBER ctype60_do_narrow(void*,unsigned short c,char){return narrow60(c);}
EXPORT const char* MEMBER ctype60_do_widen_range(void*,const char* first,const char* last,unsigned short* out){
    while(first!=last)*out++=widen60(*first++);
    return last;
}
EXPORT const unsigned short* MEMBER ctype60_do_narrow_range(void*,const unsigned short* first,const unsigned short* last,char,char* out){
    while(first!=last)*out++=narrow60(*first++);
    return last;
}

#include "guest_msvcp_filebuf.inc"
