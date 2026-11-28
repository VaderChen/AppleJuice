// 排序 facet 的比較、雜湊、排序鍵與虛擬分派共用於直譯與 resident AOT。
#define EXPORT extern "C" __declspec(dllexport)
#ifdef __i386__
#define MEMBER __attribute__((thiscall))
#else
#define MEMBER
#endif
using Word=__UINTPTR_TYPE__;
using Wide=unsigned short;
struct Collation {unsigned lcid,page;};
struct Facet {Word table,refs;Collation sort;};
#define CELL EXPORT __attribute__((section(".rdata"))) const volatile Word
CELL coll_public[5][3]{},coll_tables[5][3][5]{},coll_snapshot[5]{},coll_locinfo[2][2]{};
CELL coll_strings[2][2][3]{},coll_nls[2][2]{},coll_length{},coll_classic{},coll_base{},coll_free{},coll_create{};
// 三組 ABI 分別使用 LCID 向量、VC11/12 向量、VC14 向量與寬狀態。
CELL coll_conversion_hosts[3][2]{};
template<unsigned Layout> static bool classic_conversion(const unsigned* vector){
    return vector && (Layout==0?vector[1]==0:vector[2]!=0);
}
template<unsigned Layout> static int decode_char(Wide* out,const unsigned char* text,Word count,void* state,const unsigned* vector){
    if(!count)return 0;
    if(text && classic_conversion<Layout>(vector)){
        const auto byte=*text;
        if(out)*out=byte;
        if(Layout!=2 && state)*static_cast<unsigned*>(state)=0;
        return byte?1:0;
    }
    using Decode=int (__cdecl *)(Wide*,const unsigned char*,Word,void*,const unsigned*);
    return reinterpret_cast<Decode>(coll_conversion_hosts[Layout][0])(out,text,count,state,vector);
}
template<unsigned Layout> static int encode_char(char* out,Wide input,void* state,const unsigned* vector){
    if(input<=255 && classic_conversion<Layout>(vector)){
        if(out)*out=static_cast<char>(input);
        return 1;
    }
    using Encode=int (__cdecl *)(char*,Wide,void*,const unsigned*);
    return reinterpret_cast<Encode>(coll_conversion_hosts[Layout][1])(out,input,state,vector);
}
#define CONVERSION(Layout,Name) \
EXPORT int coll_decode_##Name(Wide* out,const unsigned char* text,Word count,void* state,const unsigned* vec){return decode_char<Layout>(out,text,count,state,vec);} \
EXPORT int coll_encode_##Name(char* out,Wide input,void* state,const unsigned* vec){return encode_char<Layout>(out,input,state,vec);}
CONVERSION(0,lcid)
CONVERSION(1,compact)
CONVERSION(2,wide)
#undef CONVERSION
#include "guest_msvcp_legacy_multibyte.inc"
#include "guest_msvcp_facet_base.inc"
#include "guest_msvcp_time_base.inc"
#include "guest_msvcp_conversion_facets.inc"
using Compare=int (MEMBER *)(Facet*,const void*,const void*,const void*,const void*);
using Transform=void* (MEMBER *)(Facet*,void*,const void*,const void*);
using Hash=int (MEMBER *)(Facet*,const void*,const void*);
EXPORT int MEMBER coll_compare(Facet* self,const void* a,const void* ae,const void* b,const void* be){
    return reinterpret_cast<Compare*>(self->table)[1](self,a,ae,b,be);
}
EXPORT void* MEMBER coll_transform(Facet* self,void* out,const void* a,const void* ae){
    return reinterpret_cast<Transform*>(self->table)[2](self,out,a,ae);
}
EXPORT int MEMBER coll_hash(Facet* self,const void* a,const void* ae){
    return reinterpret_cast<Hash*>(self->table)[3](self,a,ae);
}
template<class T> static int hash_range(const T* first,const T* last){
    unsigned hash=0;
    while(first!=last){
        hash=(hash<<8 | hash>>24)+static_cast<unsigned>(*first++);
    }
    return static_cast<int>(hash);
}
EXPORT int MEMBER coll_hash8(Facet*,const signed char* first,const signed char* last){return hash_range(first,last);}
EXPORT int MEMBER coll_hash16(Facet*,const Wide* first,const Wide* last){return hash_range(first,last);}
template<class T> static int ordinal(const T* a,const T* ae,const T* b,const T* be){
    while(a!=ae && b!=be){
        const T left=*a++,right=*b++;
        if(left!=right)return left<right?-1:1;
    }
    return (a!=ae)-(b!=be);
}
template<class T,bool Generic> static int order(Facet* self,const T* a,const T* ae,const T* b,const T* be){
    if(Generic || !self->sort.lcid)return ordinal(a,ae,b,be);
    using Nls=int (__cdecl *)(const T*,const T*,const T*,const T*,Collation*);
    return reinterpret_cast<Nls>(coll_nls[sizeof(T)!=1][0])(a,ae,b,be,&self->sort);
}
struct SmallString {Word allocator;alignas(Word) unsigned char local[16];Word length,capacity;};
struct SharedString {Word allocator;void* data;Word length,capacity;};
template<class T,bool Shared> static T* storage(void* out){
    if constexpr(Shared)return static_cast<T*>(static_cast<SharedString*>(out)->data);
    auto* str=static_cast<SmallString*>(out);
    return str->capacity<16/sizeof(T)?reinterpret_cast<T*>(str->local):*reinterpret_cast<T**>(str->local);
}
template<class T,bool Shared,bool Generic,bool OldEmpty> static void* sort_key(Facet* self,void* out,const T* first,const T* last){
    const auto& strings=coll_strings[!Shared][sizeof(T)!=1];
    using Span=void* (MEMBER *)(void*,const T*,Word,Word);
    const bool direct=Generic || (!self->sort.lcid && (sizeof(T)!=1 || !self->sort.page));
    if(direct || (!OldEmpty && first==last)){
        const Word size=(reinterpret_cast<Word>(last)-reinterpret_cast<Word>(first))/sizeof(T);
        return reinterpret_cast<Span>(strings[0])(out,first,size,0);
    }
    using Map=Word (__cdecl *)(T*,T*,const T*,const T*,const Collation*);
    const auto map=reinterpret_cast<Map>(coll_nls[sizeof(T)!=1][1]);
    // 先取得所需單元數，再建構客體所屬的字串，避免重試留下部分結果。
    const Word size=map(nullptr,nullptr,first,last,&self->sort);
    using Fill=void* (MEMBER *)(void*,Word,T,Word);
    reinterpret_cast<Fill>(strings[1])(out,size,0,0);
    if(size){
        T* data=storage<T,Shared>(out);
        if(map(data,data+size,first,last,&self->sort)!=size){
            reinterpret_cast<void (MEMBER *)(void*)>(strings[2])(out);
            reinterpret_cast<void (__cdecl *)()>(coll_length)();
        }
    }
    return out;
}
EXPORT void MEMBER coll_destroy(Facet* self){self->table=coll_base;}
EXPORT void* MEMBER coll_erase(Facet* self,unsigned flags){
    Word* block=reinterpret_cast<Word*>(self);
    auto count=(flags&2)?*--block:1;
    while(count)coll_destroy(self+--count);
    if(flags&1)reinterpret_cast<void (__cdecl *)(void*)>(coll_free)(block);
    return self;
}
static Collation read_sort(unsigned row){
    const auto pair=reinterpret_cast<unsigned long long (__cdecl *)()>(coll_snapshot[row])();
    return {static_cast<unsigned>(pair),static_cast<unsigned>(pair>>32)};
}
static Collation named_sort(unsigned row,const char* name){
    alignas(Word) unsigned char info[sizeof(Word)+4*(16+3*sizeof(Word))];
    using Begin=void* (MEMBER *)(void*,const char*);
    using End=void (MEMBER *)(void*);
    reinterpret_cast<Begin>(coll_locinfo[row-3][0])(info,name);
    const auto snapshot=read_sort(row);
    reinterpret_cast<End>(coll_locinfo[row-3][1])(info);
    return snapshot;
}
static Facet* construct(Facet* self,Word table,Word refs,Collation sort){
    self->table=table;self->refs=refs;self->sort=sort;return self;
}
EXPORT Word __cdecl coll_cat60(){return 1;}
static Word category(unsigned ver,unsigned kind,Facet** slot,Collation sort){
    using Create=Word (__cdecl *)(unsigned,unsigned,Facet**,const Collation*);
    return reinterpret_cast<Create>(coll_create)(ver,15+kind,slot,&sort);
}
static const char* locale_name(const void* locale){
    const auto imp=*static_cast<const Word*>(locale);
    const auto field=imp+4*sizeof(Word)+8;
    if(imp==coll_classic)return *reinterpret_cast<const char* const*>(field);
    const auto& text=*reinterpret_cast<const SmallString*>(field);
    return text.capacity<16?reinterpret_cast<const char*>(text.local):*reinterpret_cast<const char* const*>(text.local);
}
#define FACET(V,R,K,T) \
    EXPORT Facet* MEMBER coll_refs_##V##_##K(Facet* self,Word refs){return construct(self,coll_public[R][K],refs,{});} \
    EXPORT Facet* MEMBER coll_info_##V##_##K(Facet* self,const void*,Word refs){return construct(self,coll_public[R][K],refs,read_sort(R));} \
    EXPORT void MEMBER coll_init_##V##_##K(Facet* self,const void*){self->sort=read_sort(R);} \
    EXPORT void MEMBER coll_default_##V##_##K(Facet* self){coll_refs_##V##_##K(self,0);} \
    EXPORT int MEMBER coll_order_##V##_##K(Facet* self,const T* a,const T* ae,const T* b,const T* be){return order<T,K==1>(self,a,ae,b,be);} \
    EXPORT void* MEMBER coll_key_##V##_##K(Facet* self,void* out,const T* a,const T* ae){return sort_key<T,V==60,K==1,(V<=70)>(self,out,a,ae);}
#define CAT1(V,R,K,T) FACET(V,R,K,T) \
    EXPORT Word __cdecl coll_cat_##V##_##K(Facet** slot){return slot && !*slot?category(V,K,slot,{}):1;}
#define NAMED(V,R,K,T) \
    EXPORT Facet* MEMBER coll_named_##V##_##K(Facet* self,const char* name,Word refs){return construct(self,coll_public[R][K],refs,named_sort(R,name));}
#define CAT2(V,R,K,T) FACET(V,R,K,T) NAMED(V,R,K,T) \
    EXPORT Word __cdecl coll_cat_##V##_##K(Facet** slot,const void* loc){return slot && !*slot?category(V,K,slot,named_sort(R,locale_name(loc))):1;}
#define KINDS(M,V,R) M(V,R,0,unsigned char) M(V,R,1,Wide) M(V,R,2,Wide)
FACET(60,0,0,unsigned char) FACET(60,0,1,Wide)
#ifdef __i386__
KINDS(CAT1,70,1) KINDS(CAT1,71,2)
#endif
KINDS(CAT1,80,3) KINDS(NAMED,80,3) KINDS(CAT2,90,4)
