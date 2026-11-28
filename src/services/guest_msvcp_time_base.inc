// time_base 只在 locale::facet 上增加型別身分。VC11 起參考計數縮為 long。
CELL time_base_tables[11][4]{},time_base_public[11]{},time_base_parent[3]{};
template<class Count> struct TimeFacet {Word table;Count refs;};
template<unsigned Row,class Count>
static TimeFacet<Count>* time_construct(TimeFacet<Count>* self,Word refs){
    self->table=time_base_public[Row];
    self->refs=static_cast<Count>(refs);
    return self;
}
#define TIME_BASE_CTORS(row,count) \
    EXPORT void* MEMBER time_refs_##row(TimeFacet<count>* self,Word refs){return time_construct<row>(self,refs);} \
    EXPORT void MEMBER time_default_##row(TimeFacet<count>* self){time_construct<row>(self,0);}
TIME_BASE_CTORS(0,Word)
#ifdef __i386__
TIME_BASE_CTORS(1,Word) TIME_BASE_CTORS(2,Word)
#endif
TIME_BASE_CTORS(3,Word) TIME_BASE_CTORS(4,Word) TIME_BASE_CTORS(5,Word)
TIME_BASE_CTORS(6,unsigned) TIME_BASE_CTORS(7,unsigned) TIME_BASE_CTORS(9,unsigned) TIME_BASE_CTORS(10,unsigned)
#undef TIME_BASE_CTORS
template<unsigned Parent,class Count>
static void* time_erase(TimeFacet<Count>* self,unsigned flags){
    auto* allocation=reinterpret_cast<Word*>(self);
    const Word count=(flags&2)?*--allocation:1;
    for(auto n=count;n;--n)self[n-1].table=time_base_parent[Parent];
    if(flags&1)reinterpret_cast<void (__cdecl *)(void*)>(coll_free)(allocation);
    return self;
}
#define TIME_BASE_DTORS(parent,count) \
    EXPORT void MEMBER time_destroy_##parent(TimeFacet<count>* self){self->table=time_base_parent[parent];} \
    EXPORT void* MEMBER time_erase_##parent(TimeFacet<count>* self,unsigned flags){return time_erase<parent>(self,flags);}
TIME_BASE_DTORS(0,Word) TIME_BASE_DTORS(1,unsigned) TIME_BASE_DTORS(2,unsigned)
#undef TIME_BASE_DTORS
