// 舊版 num_get 與 num_put 的建構、參考計數與語系轉換快照。
#include "msvcp_money_source.hpp"
#define EXPORT extern "C" __declspec(dllexport)
#ifdef __i386__
#define MEMBER __attribute__((thiscall))
#else
#define MEMBER
#endif
using Word=__UINTPTR_TYPE__;
#define CELL EXPORT __attribute__((section(".rdata"))) const volatile Word
CELL prepare_money_punct{},money_base_tables[5][2]{},money_punct_tables[5][3][3][11]{};
CELL numeric_tables[7][6]{},facet_bases[2]{},read_cvt{},create_facet{},release_storage{};
struct NumericFacet {Word table,refs;};
using Conversion=unsigned long long (__cdecl *)();
using Create=Word (__cdecl *)(unsigned,unsigned,void**,const void*);
using Release=void (__cdecl *)(void*);

EXPORT void MEMBER init_cvt(NumericFacet* self,const void*){
    const auto value=reinterpret_cast<Conversion>(read_cvt)();
    auto out=reinterpret_cast<unsigned*>(self+1);
    out[0]=static_cast<unsigned>(value);out[1]=static_cast<unsigned>(value>>32);
}
EXPORT void MEMBER init_empty(NumericFacet*,const void*){}
EXPORT void MEMBER destroy_old(NumericFacet* self){self->table=facet_bases[0];}
EXPORT void MEMBER destroy11(NumericFacet* self){self->table=facet_bases[1];}
EXPORT Word __cdecl category60(){return 4;}
template<unsigned Version,unsigned Row,unsigned Type> static NumericFacet* construct(NumericFacet* self,Word refs,bool from_info){
    self->table=numeric_tables[Row][Type];
    if constexpr(Version==110)*reinterpret_cast<unsigned*>(&self->refs)=static_cast<unsigned>(refs);
    else self->refs=refs;
    if constexpr(Version>=71 && Version<=100){
        // 無 _Locinfo 引數的建構子以 "C" 建立暫時語系；有引數時讀取目前已套用的 LC_CTYPE。
        if(from_info)init_cvt(self,nullptr);
        else{auto cvt=reinterpret_cast<unsigned*>(self+1);cvt[0]=0;cvt[1]=0;}
    }
    return self;
}
template<unsigned Version> static void* erase(NumericFacet* self,unsigned flags){
    Word* allocation=reinterpret_cast<Word*>(self);
    Word count=1;
    if(flags&2)count=*--allocation;
    constexpr Word stride=sizeof(NumericFacet)+(Version>=71 && Version<=100?8:0);
    for(auto n=count;n;--n){
        auto item=reinterpret_cast<NumericFacet*>(reinterpret_cast<unsigned char*>(self)+(n-1)*stride);
        item->table=facet_bases[Version==110];
    }
    if(flags&1)reinterpret_cast<Release>(release_storage)(allocation);
    return self;
}
EXPORT void* MEMBER erase_short(NumericFacet* self,unsigned flags){return erase<60>(self,flags);}
EXPORT void* MEMBER erase_cvt(NumericFacet* self,unsigned flags){return erase<90>(self,flags);}
EXPORT void* MEMBER erase11(NumericFacet* self,unsigned flags){return erase<110>(self,flags);}
#define NC(V,R,T) \
    EXPORT NumericFacet* MEMBER refs##V##_##T(NumericFacet* self,Word refs){return construct<V,R,T>(self,refs,false);} \
    EXPORT NumericFacet* MEMBER info##V##_##T(NumericFacet* self,const void*,Word refs){return construct<V,R,T>(self,refs,true);} \
    EXPORT void MEMBER closure##V##_##T(NumericFacet* self){construct<V,R,T>(self,0,false);}
#define CAT1(V,R,T) NC(V,R,T) \
    EXPORT Word __cdecl category##V##_##T(void** slot){return slot && !*slot?reinterpret_cast<Create>(create_facet)(V,T,slot,nullptr):4;}
#define CAT2(V,R,T) NC(V,R,T) \
    EXPORT Word __cdecl category##V##_##T(void** slot,const void* locale){return slot && !*slot?reinterpret_cast<Create>(create_facet)(V,T,slot,locale):4;}
#define SIX(M,V,R) M(V,R,0) M(V,R,1) M(V,R,2) M(V,R,3) M(V,R,4) M(V,R,5)
NC(60,0,0) NC(60,0,1) NC(60,0,2) NC(60,0,3)
#ifdef __i386__
SIX(CAT1,70,1) SIX(CAT1,71,2)
#endif
SIX(CAT1,80,3) SIX(CAT2,90,4) SIX(CAT2,100,5) SIX(CAT2,110,6)

template<unsigned Row> static NumericFacet* construct_money_base(NumericFacet* self,Word refs){
    self->table=reinterpret_cast<Word>(&money_base_tables[Row][1]);
    self->refs=refs;
    return self;
}
#define MONEY_BASE(V,R) \
    EXPORT NumericFacet* MEMBER moneyrefs##V(NumericFacet* self,Word refs){return construct_money_base<R>(self,refs);} \
    EXPORT void MEMBER moneyclosure##V(NumericFacet* self){construct_money_base<R>(self,0);}
MONEY_BASE(60,0)
#ifdef __i386__
MONEY_BASE(70,1) MONEY_BASE(71,2)
#endif
MONEY_BASE(80,3) MONEY_BASE(90,4)
#undef MONEY_BASE

#include "guest_msvcp_money_output.inc"
#include "guest_msvcp_money_pattern.inc"

#include "guest_msvcp_money_lifetime.inc"

#include "guest_msvcp_messages.inc"
