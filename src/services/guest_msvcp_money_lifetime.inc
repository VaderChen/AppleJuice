// 物件的 RTTI、引用次數、國際旗標與四欄格式由客體建構子發布。
template<unsigned V> __attribute__((noinline)) static MoneyPunctuation* construct_punctuation(
    MoneyPunctuation* self,unsigned kind,unsigned family,Word references,bool intl,bool defaults,
    MoneyLocaleSource source,const void* locale,MoneyPunctuation** slot=nullptr){
    unsigned char flags[8];
    self=reinterpret_cast<PrepareMoney>(prepare_money_punct)(V,kind,self,flags,source,locale,intl,slot);
    constexpr unsigned row=V==60?0:V==70?1:V==71?2:V==80?3:4;
    self->prefix[0]=reinterpret_cast<Word>(&money_punct_tables[row][kind][family][1]);
    self->prefix[1]=references;
    self->international=intl;
    apply_money_formats<V>(self,defaults,flags);
    if(slot)*slot=self;
    return self;
}
EXPORT MoneyPunctuation* __cdecl modern_mp_create(unsigned version,unsigned kind,Word table,bool international,
                                                  const char* locale,bool defaults,MoneyPunctuation** slot){
    unsigned char flags[8];
    auto* self=reinterpret_cast<PrepareMoney>(prepare_money_punct)(version,kind,nullptr,flags,
        MoneyLocaleSource::Named,locale,international,slot);
    self->prefix[0]=table;
    self->prefix[1]=0;
    self->international=international;
    apply_money_formats<120>(self,defaults,flags);
    *slot=self;
    return self;
}
EXPORT void MEMBER mp_destroy(MoneyPunctuation* self){
    const auto release=reinterpret_cast<Release>(release_storage);
    release(reinterpret_cast<void*>(self->prefix[2]));
    for(unsigned i=4;i<=6;++i)release(reinterpret_cast<void*>(self->prefix[i]));
    self->prefix[0]=facet_bases[0];
}
template<bool Cvt> static void* delete_punctuation(MoneyPunctuation* self,unsigned flags){
    Word* allocation=reinterpret_cast<Word*>(self);
    Word count=(flags&2)?*--allocation:1;
    constexpr Word size=(7*sizeof(Word)+(Cvt?24:13)+sizeof(Word)-1)&~(sizeof(Word)-1);
    for(;count;--count){
        auto tail=reinterpret_cast<unsigned char*>(self)+(count-1)*size;
        mp_destroy(reinterpret_cast<MoneyPunctuation*>(tail));
    }
    if(flags&1)reinterpret_cast<Release>(release_storage)(allocation);
    return self;
}
EXPORT void* MEMBER mp_delete_short(MoneyPunctuation* self,unsigned flags){return delete_punctuation<false>(self,flags);}
EXPORT void* MEMBER mp_delete_cvt(MoneyPunctuation* self,unsigned flags){return delete_punctuation<true>(self,flags);}
using MP=MoneyPunctuation;
using ML=MoneyLocaleSource;
#define MB_REFS(V,K) EXPORT MP* MEMBER mb_refs##V##_##K(MP* self,Word refs,bool intl){ \
    return construct_punctuation<V>(self,K,0,refs,intl,false,ML::Classic,nullptr);}
#define MB_SOURCE(V,K,N,S,A) EXPORT MP* MEMBER mb_##N##V##_##K(MP* self,const void* locale,Word refs,bool intl A){ \
    return construct_punctuation<V>(self,K,0,refs,intl,MP_DEFAULT_VALUE,S,locale);}
#define MP_REFS(V,T) EXPORT MP* MEMBER mp_refs##V##_##T(MP* self,Word refs){ \
    return construct_punctuation<V>(self,T/2,1+T%2,refs,T%2,false,ML::Classic,nullptr);} \
    EXPORT void MEMBER mp_closure##V##_##T(MP* self){mp_refs##V##_##T(self,0);}
#define MP_SOURCE(V,T,N,S,A) EXPORT MP* MEMBER mp_##N##V##_##T(MP* self,const void* locale,Word refs A){ \
    return construct_punctuation<V>(self,T/2,1+T%2,refs,T%2,MP_DEFAULT_VALUE,S,locale);}
template<unsigned V,unsigned T>
static Word money_category(MP** slot,const void* locale){
    if(slot && !*slot)
        construct_punctuation<V>(nullptr,T/2,1+T%2,0,T%2,V==90,V==90?ML::Locale:ML::Classic,locale,slot);
    return 3;
}
#define MP_CAT(V,T) EXPORT Word __cdecl mp_cat##V##_##T(MP** slot){return money_category<V,T>(slot,nullptr);}
#define MP_CAT90(T) EXPORT Word __cdecl mp_cat90_##T(MP** slot,const void* locale){return money_category<90,T>(slot,locale);}
#define MP_DEFAULT_VALUE false
#define MB_OLD(V,K) MB_REFS(V,K) MB_SOURCE(V,K,info,ML::Active,)
#define MP_OLD(V,T) MP_REFS(V,T) MP_SOURCE(V,T,info,ML::Active,)
MB_OLD(60,0) MB_OLD(60,1)
MP_OLD(60,0) MP_OLD(60,1) MP_OLD(60,2) MP_OLD(60,3)
#define EACH_KIND(M,V) M(V,0) M(V,1) M(V,2)
#define EACH_TYPE(M,V) M(V,0) M(V,1) M(V,2) M(V,3) M(V,4) M(V,5)
#define MP_7(V,T) MP_OLD(V,T) MP_CAT(V,T)
#ifdef __i386__
EACH_KIND(MB_OLD,70) EACH_TYPE(MP_7,70)
EACH_KIND(MB_OLD,71) EACH_TYPE(MP_7,71)
#endif
#define MB_8(V,K) MB_OLD(V,K) MB_SOURCE(V,K,named,ML::Named,)
#define MP_NAMED(V,T) MP_SOURCE(V,T,named,ML::Named,)
#define MP_8(V,T) MP_7(V,T) MP_NAMED(V,T)
EACH_KIND(MB_8,80) EACH_TYPE(MP_8,80)
EACH_TYPE(MP_NAMED,90)
#undef MP_DEFAULT_VALUE
#define MP_DEFAULT_VALUE defaults
#define MP_BOOL ,bool defaults
#define MB_9(V,K) MB_REFS(V,K) MB_SOURCE(V,K,info,ML::Active,MP_BOOL) MB_SOURCE(V,K,named,ML::Named,MP_BOOL)
#define MP_9(V,T) MP_REFS(V,T) MP_SOURCE(V,T,info,ML::Active,MP_BOOL) MP_CAT90(T)
EACH_KIND(MB_9,90) EACH_TYPE(MP_9,90)
