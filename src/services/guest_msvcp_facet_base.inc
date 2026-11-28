// 公開虛擬表與物件共用同一個 CRT 身分。抽象基底只有 vptr，複製與賦值沒有資料成員。
CELL facet_public[9][2]{},facet_vtables[9][2][4]{};
template<unsigned Row,bool Base> static Word* facet_reset(Word* self){
    *self=facet_public[Row][Base];return self;
}
template<unsigned Row> static Word* facet_construct(Word* self,Word refs){
    if constexpr(Row>=6)*reinterpret_cast<unsigned*>(self+1)=static_cast<unsigned>(refs);
    else self[1]=refs;
    return facet_reset<Row,false>(self);
}
template<unsigned Row,bool Base> static Word* facet_erase(Word* self,unsigned flags){
    auto* allocation=self;
    const Word count=flags&2?*--allocation:1;
    for(auto n=count;n;--n)facet_reset<Row,(Row>=6)>(self+(n-1)*(Base?1:2));
    if(flags&1)reinterpret_cast<void (__cdecl *)(void*)>(coll_free)(allocation);
    return self;
}
#define FACET(row) \
    EXPORT Word* MEMBER facet_construct_##row(Word* self,Word n){return facet_construct<row>(self,n);} \
    EXPORT void MEMBER facet_default_##row(Word* self){facet_construct<row>(self,0);} \
    EXPORT void MEMBER facet_destroy_##row(Word* self){facet_reset<row,(row>=6)>(self);} \
    EXPORT Word* MEMBER facet_erase_##row(Word* self,unsigned flags){return facet_erase<row,false>(self,flags);}
#define FACET_BASE(row) \
    FACET(row) \
    EXPORT Word* MEMBER facet_base_ctor_##row(Word* self){return facet_reset<row,true>(self);} \
    EXPORT Word* MEMBER facet_base_copy_##row(Word* self,const Word*){return facet_reset<row,true>(self);} \
    EXPORT void MEMBER facet_base_destroy_##row(Word* self){facet_reset<row,true>(self);} \
    EXPORT Word* MEMBER facet_base_erase_##row(Word* self,unsigned flags){return facet_erase<row,true>(self,flags);}
FACET(0)
#ifdef __i386__
FACET(1) FACET(2)
#endif
FACET(3) FACET(4) FACET(5) FACET_BASE(6) FACET_BASE(7) FACET_BASE(8)
#undef FACET_BASE
#undef FACET
EXPORT Word* MEMBER facet_base_assign(Word* self,const Word*){return self;}
EXPORT Word __cdecl facet_category(){return ~Word{};}
EXPORT void MEMBER facet_retain32(Word* self){
    __atomic_fetch_add(reinterpret_cast<unsigned*>(self+1),1U,__ATOMIC_SEQ_CST);
}
EXPORT Word* MEMBER facet_release32(Word* self){
    auto* refs=reinterpret_cast<unsigned*>(self+1);
    unsigned count=__atomic_load_n(refs,__ATOMIC_SEQ_CST);
    while(count && !__atomic_compare_exchange_n(refs,&count,count-1,false,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST)){}
    return count<=1?self:nullptr;
}
