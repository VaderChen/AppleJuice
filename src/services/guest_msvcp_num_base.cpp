#define EXPORT extern "C" __declspec(dllexport)
#ifdef __i386__
#define MEMBER __attribute__((thiscall))
extern "C" __declspec(dllimport) unsigned long long __stdcall RtlExtendedLargeIntegerDivide(unsigned long long,unsigned,unsigned*);
#else
#define MEMBER
#endif
#include "guest_crt_integer_text.h"
#include "msvcp_ios_access.hpp"
using Wide=unsigned short;
using Size=__SIZE_TYPE__;
using Address=__UINTPTR_TYPE__;
#include "guest_msvcp_output_iterator.hpp"

// 由載入器連至同版的 _Iput。VC6 指標另走 _Putc 與 _Rep，避開整數分組。
EXPORT __attribute__((section(".rdata"))) const volatile Address integer_fields[7][3]{};
EXPORT __attribute__((section(".rdata"))) const volatile Address pointer60_fields[2][2]{};
namespace {
template<unsigned Version> struct Profile;
#define NUM_BASE_PROFILE(ver,row) template<> struct Profile<ver>{static constexpr unsigned index=row;};
#include "msvcp_num_base_profiles.inc"
#undef NUM_BASE_PROFILE
static Size text_size(const char* text){Size n=0;while(text[n])++n;return n;}

static __attribute__((noinline)) Size format_value(char* text,unsigned long long value,unsigned slot,unsigned flags){
    // %p 固定使用指標寬度的大寫十六進位。整數則依傳入型別決定十進位符號與非十進位位寬。
    if(slot==1){
        constexpr Size n=2*sizeof(void*);
        constexpr char digits[]="0123456789ABCDEF";
        for(Size i=n;i;--i){text[i-1]=digits[value&15];value>>=4;}
        text[n]=0;return n;
    }
    const auto base=flags&0xe00;
    const unsigned radix=base==0x400?8:base==0x800?16:10;
    const unsigned bits=slot<=5?64:32;
    const bool sign=slot==5 || slot==7;
    char* digits=text;
    if(value && (flags&8) && radix!=10){*digits++='0';if(radix==16)*digits++=(flags&4)?'X':'x';}
    if(radix==10 && sign && (flags&32) && !(value>>(bits-1)))*digits++='+';
    format_integer(value,bits,sign,digits,65,radix,0);
    const auto count=text_size(digits);
    if(radix==16 && (flags&4))for(Size i=0;i<count;++i)
        if(digits[i]>='a' && digits[i]<='f')digits[i]-='a'-'A';
    return static_cast<Size>(digits-text)+count;
}
template<class Unit> static NumDest* pointer60(unsigned kind,NumDest* out,NumDest dest,unsigned char* ios,
                                               Unit fill,const char* text,Size count){
    constexpr x64arm::msvcp_ios::Layout layout{sizeof(void*),60};
    auto& width=*reinterpret_cast<__INTPTR_TYPE__*>(ios+layout.width());
    const Size padding=width>0 && static_cast<Size>(width)>count?static_cast<Size>(width)-count:0;
    const bool left=(*reinterpret_cast<unsigned*>(ios+layout.flags())&0x1c0)==0x40;
    using Span=NumDest* (__cdecl *)(NumDest*,NumDest,const char*,Size);
    using Repeat=NumDest* (__cdecl *)(NumDest*,NumDest,Unit,Size);
    const auto span=reinterpret_cast<Span>(pointer60_fields[kind][0]);
    const auto repeat=reinterpret_cast<Repeat>(pointer60_fields[kind][1]);
    if(!left)repeat(&dest,dest,fill,padding);
    span(&dest,dest,text,count);
    width=0;
    return repeat(out,dest,fill,left?padding:0);
}
template<unsigned Ver,unsigned Kind,class It,class Unit>
static __attribute__((noinline)) It* put_value(const void* self,It* out,It dest,unsigned char* ios,
                                    Unit fill,unsigned long long value,unsigned slot){
    char text[132]; // 最長 64 位元八進位欄位，即使逐位插入分組亦可原地擴充。
    const auto flags=*reinterpret_cast<const unsigned*>(ios+x64arm::msvcp_ios::Layout{sizeof(void*),Ver}.flags());
    const Size n=format_value(text,value,slot,flags);
    if constexpr(Ver==60){if(slot==1)return pointer60(Kind,out,dest,ios,fill,text,n);}
    const Address field=integer_fields[Profile<Ver>::index][Kind];
    if constexpr(Ver<=70){
        using Fn=It* (__cdecl *)(It*,It,void*,Unit,char*,Size);
        return reinterpret_cast<Fn>(field)(out,dest,ios,fill,text,n);
    }else{
        using Fn=It* (__cdecl *)(const void*,It*,It,void*,Unit,char*,Size);
        return reinterpret_cast<Fn>(field)(self,out,dest,ios,fill,text,n);
    }
}
}
#define BASE(ver,k,It,Unit,slot,T) \
    EXPORT It* MEMBER npbase##ver##_##k##_##slot(const void* self,It* out,It dest,unsigned char* ios,Unit fill,T value){ \
        return put_value<ver,k>(self,out,dest,ios,fill,static_cast<unsigned long long>(value),slot); }
#define WORDS(v,k,I,U) BASE(v,k,I,U,1,Address) BASE(v,k,I,U,6,unsigned long) BASE(v,k,I,U,7,unsigned long)
#define QUADS(v,k,I,U) BASE(v,k,I,U,4,unsigned long long) BASE(v,k,I,U,5,unsigned long long)
#define ALL(v,k,I,U) WORDS(v,k,I,U) QUADS(v,k,I,U)
#define SET(v,I) ALL(v,0,I,unsigned char) ALL(v,1,I,Wide) ALL(v,2,I,Wide)
// VC6 Win32 的串流可插入 64 位元整數，num_put 公開虛擬表只含其餘槽。
ALL(60,0,NumDest,unsigned char) ALL(60,1,NumDest,Wide)
#ifdef __i386__
SET(70,NumDest) SET(71,NumDest)
#endif
SET(80,NumDest80) SET(90,NumDest) SET(100,NumDest) SET(110,NumDest)

#include "guest_msvcp_num_base_float.inc"
#include "guest_msvcp_num_base_bool.inc"

#include "guest_msvcp_sto.inc"

// VC10 的 codecvt<char,char,int> 保留來源與目的地。公開成員仍經由物件的虛擬表，讓衍生 facet 能覆寫轉換。
namespace {
struct ConversionFacet { const Address* table; };
using Transfer=int (MEMBER *)(ConversionFacet*,int*,const char*,const char*,const char**,char*,char*,char**);
using Finish=int (MEMBER *)(ConversionFacet*,int*,char*,char*,char**);
using Length=int (MEMBER *)(ConversionFacet*,const int*,const char*,const char*,Size);
template<class Function>
Function conversion_slot(ConversionFacet* self,unsigned index){return reinterpret_cast<Function>(self->table[index]);}
}
EXPORT int MEMBER identity_transfer(ConversionFacet*,int*,const char* first,const char*,const char** next,char* output,char*,char** end){
    *next=first;*end=output;return 3;
}
EXPORT int MEMBER identity_unshift(ConversionFacet*,int*,char* first,char*,char** next){*next=first;return 3;}
EXPORT int MEMBER identity_length(ConversionFacet*,const int*,const char* first,const char* last,Size max){
    const Size count=reinterpret_cast<Address>(last)-reinterpret_cast<Address>(first);
    return static_cast<int>(count<max?count:max);
}
EXPORT bool MEMBER identity_true(ConversionFacet*){return true;}
EXPORT int MEMBER identity_one(ConversionFacet*){return 1;}
EXPORT bool MEMBER dispatch_noconv(ConversionFacet* self){return conversion_slot<bool (MEMBER *)(ConversionFacet*)>(self,1)(self);}
EXPORT int MEMBER dispatch_max(ConversionFacet* self){return conversion_slot<int (MEMBER *)(ConversionFacet*)>(self,2)(self);}
EXPORT int MEMBER dispatch_encoding(ConversionFacet* self){return conversion_slot<int (MEMBER *)(ConversionFacet*)>(self,3)(self);}
EXPORT int MEMBER dispatch_in(ConversionFacet* self,int* state,const char* first,const char* last,const char** next,char* out,char* limit,char** end){
    return conversion_slot<Transfer>(self,4)(self,state,first,last,next,out,limit,end);
}
EXPORT int MEMBER dispatch_out(ConversionFacet* self,int* state,const char* first,const char* last,const char** next,char* out,char* limit,char** end){
    return conversion_slot<Transfer>(self,5)(self,state,first,last,next,out,limit,end);
}
EXPORT int MEMBER dispatch_unshift(ConversionFacet* self,int* state,char* first,char* last,char** next){
    return conversion_slot<Finish>(self,6)(self,state,first,last,next);
}
// VC6 沒有 unshift，length 位於第六槽。VC7／7.1 的窄字元 unshift 保留呼叫端的 next 值。
EXPORT int MEMBER dispatch_length_vc6(ConversionFacet* self,int* state,const char* first,const char* last,Size max){
    using LegacyLength=int (MEMBER *)(ConversionFacet*,int*,const char*,const char*,Size);
    return conversion_slot<LegacyLength>(self,6)(self,state,first,last,max);
}
EXPORT int MEMBER identity_unshift_vc7(ConversionFacet*,int*,char*,char*,char**){return 3;}
EXPORT int MEMBER dispatch_length(ConversionFacet* self,const int* state,const char* first,const char* last,Size max){
    return conversion_slot<Length>(self,7)(self,state,first,last,max);
}

// VC6～10 的參考計數為 size_t；全一值表示靜態存活，零參考由呼叫方執行刪除解構子。
namespace {
struct CountedFacet {void* table;Size references;};
bool change_facet_count(CountedFacet* self,bool retain){
    Size count=__atomic_load_n(&self->references,__ATOMIC_ACQUIRE);
    for(;;){
        if(count==~Size(0))return false;
        if(!retain && !count)return true;
        const Size next=retain?count+1:count-1;
        if(__atomic_compare_exchange_n(&self->references,&count,next,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return !next;
    }
}
}
EXPORT void MEMBER facet_retain(CountedFacet* self){change_facet_count(self,true);}
EXPORT CountedFacet* MEMBER facet_release(CountedFacet* self){return change_facet_count(self,false)?self:nullptr;}

#include "msvcp_legacy_locale_compare.hpp"
namespace {
using Locale=CountedFacet*;
using DeleteFacet=void* (MEMBER *)(CountedFacet*,unsigned);

void release_locale(Locale value){
    if(value && change_facet_count(value,false))
        (*static_cast<DeleteFacet*>(value->table))(value,1);
}

struct LocaleMemory {
    using Word=Address;
    static constexpr unsigned word_bytes=sizeof(void*),width=1;
    Word word(Word at)const{return *reinterpret_cast<const Word*>(at);}
    unsigned byte(Word at)const{return *reinterpret_cast<const unsigned char*>(at);}
};
template<bool Shared>
bool equal_locale(const Locale* left,const Locale* right){
    LocaleMemory memory;
    return x64arm::msvcp_legacy_locale::equal<Shared>(memory,reinterpret_cast<Address>(*left),reinterpret_cast<Address>(*right));
}
}
EXPORT Locale* MEMBER locale_adopt(Locale* self,Locale value){*self=value;return self;}
EXPORT Locale* MEMBER locale_deferred(Locale* self,int){return self;}
EXPORT Locale* MEMBER locale_copy(Locale* self,const Locale* other){
    *self=*other;
    change_facet_count(*self,true);
    return self;
}
EXPORT Locale* MEMBER locale_assign(Locale* self,const Locale* other){
    if(*self!=*other){
        release_locale(*self);
        locale_copy(self,other);
    }
    return self;
}
EXPORT void MEMBER locale_destroy(Locale* self){release_locale(*self);}
EXPORT bool MEMBER locale_equal_shared(const Locale* self,const Locale* other){return equal_locale<true>(self,other);}
EXPORT bool MEMBER locale_unequal_shared(const Locale* self,const Locale* other){return !equal_locale<true>(self,other);}
EXPORT bool MEMBER locale_equal_small(const Locale* self,const Locale* other){return equal_locale<false>(self,other);}
EXPORT bool MEMBER locale_unequal_small(const Locale* self,const Locale* other){return !equal_locale<false>(self,other);}

#include "guest_msvcp_codecvt_wide.inc"
