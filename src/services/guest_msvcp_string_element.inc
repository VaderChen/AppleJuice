// 成員入口沿用此翻譯單元的字串版面。需要配置新客體緩衝區才進入宿主分離服務。
#ifdef __i386__
#define VC6_COW_MEMBER "AAEXXZ"
#else
#define VC6_COW_MEMBER "AEAAXXZ"
#endif
template<typename Unit> struct CowCalls;
#define COW_CALLS(tag,Unit,code,zero) \
    using tag##CowCall=void (MEMBER *)(SharedString<Unit>*); \
    extern "C" tag##CowCall const tag##_freeze asm("__imp_?_Freeze@" X64ARM_MSVC_STRING_CLASS(code) VC6_COW_MEMBER); \
    extern "C" tag##CowCall const tag##_split asm("__imp_?_Split@" X64ARM_MSVC_STRING_CLASS(code) VC6_COW_MEMBER); \
    template<> struct CowCalls<Unit>{ \
        static const Unit* empty(){return zero;} \
        static void freeze(SharedString<Unit>* s){tag##_freeze(s);} \
        static void split(SharedString<Unit>* s){tag##_split(s);} \
    };
COW_CALLS(D,unsigned char,"D",empty_char)
COW_CALLS(W,unsigned short,"G",empty_word)

template<bool freeze,typename Unit> static void prepare_cow(SharedString<Unit>* s){
    if(!s->pointer)return;
    auto* refs=reinterpret_cast<unsigned char*>(const_cast<Unit*>(s->pointer))-1;
    if(*refs==255)return;
    if(!*refs){
        if constexpr(freeze)*refs=255;
        return;
    }
    if constexpr(freeze)CowCalls<Unit>::freeze(s);
    else CowCalls<Unit>::split(s);
}

template<bool checked,bool readonly,typename Unit>
static Size cow_element(SharedString<Unit>* s,Size index){
    if constexpr(checked){
        if(index>=s->size){range_error();__builtin_unreachable();}
    }else if(!s->pointer || (!readonly && index>s->size)){
        return reinterpret_cast<Size>(CowCalls<Unit>::empty());
    }
    if constexpr(!readonly)prepare_cow<true>(s);
    return reinterpret_cast<Size>(s->pointer)+index*sizeof(Unit);
}
template<bool past,bool readonly,typename Unit> static Size cow_position(SharedString<Unit>* s){
    if constexpr(!readonly)prepare_cow<true>(s);
    const auto p=reinterpret_cast<Size>(s->pointer);
    return past && p?p+s->size*sizeof(Unit):p;
}
#define COW_ITERATOR(tag,Unit,name,past) \
    EXPORT Size MEMBER guest_cow_##tag##_##name##_pointer(SharedString<Unit>* s){return cow_position<past,false>(s);} \
    EXPORT Size MEMBER guest_cow_##tag##_##name##_pointer_const(SharedString<Unit>* s){return cow_position<past,true>(s);} \
    EXPORT Size* MEMBER guest_cow_##tag##_##name##_iterator(SharedString<Unit>* s,Size* out){*out=cow_position<past,false>(s);return out;} \
    EXPORT Size* MEMBER guest_cow_##tag##_##name##_iterator_const(SharedString<Unit>* s,Size* out){*out=cow_position<past,true>(s);return out;}
#define COW_ELEMENTS(tag,Unit) \
    EXPORT void MEMBER guest_cow_##tag##_freeze(SharedString<Unit>* s){prepare_cow<true>(s);} \
    EXPORT void MEMBER guest_cow_##tag##_split(SharedString<Unit>* s){prepare_cow<false>(s);} \
    EXPORT Size MEMBER guest_cow_##tag##_at(SharedString<Unit>* s,Size i){return cow_element<true,false>(s,i);} \
    EXPORT Size MEMBER guest_cow_##tag##_at_const(SharedString<Unit>* s,Size i){return cow_element<true,true>(s,i);} \
    EXPORT Size MEMBER guest_cow_##tag##_index(SharedString<Unit>* s,Size i){return cow_element<false,false>(s,i);} \
    EXPORT Size MEMBER guest_cow_##tag##_index_const(SharedString<Unit>* s,Size i){return cow_element<false,true>(s,i);} \
    COW_ITERATOR(tag,Unit,begin,false) COW_ITERATOR(tag,Unit,end,true)
COW_ELEMENTS(D,unsigned char)
COW_ELEMENTS(W,unsigned short)

// 以整數形成 ABI 所回傳的位址；未檢查下標的版本不會提早存取該位址。
template<typename Unit> static Size small_element(const SmallString<Unit>* s,Size index){
    return reinterpret_cast<Size>(s->data())+index*sizeof(Unit);
}
#define SMALL_ELEMENTS(tag,Unit) \
    EXPORT Size MEMBER guest_##tag##_at(const SmallString<Unit>* s,Size i){ \
        if(i>=s->size){range_error();__builtin_unreachable();}return small_element(s,i);} \
    EXPORT Size MEMBER guest_##tag##_index(const SmallString<Unit>* s,Size i){ \
        if(i>s->size)_invalid_parameter(nullptr,nullptr,nullptr,0,0);return small_element(s,i);} \
    EXPORT Size MEMBER guest_##tag##_index_unchecked(const SmallString<Unit>* s,Size i){return small_element(s,i);} \
    EXPORT Size* MEMBER guest_##tag##_begin_thin(const SmallString<Unit>* s,Size* out){*out=small_element(s,0);return out;} \
    EXPORT Size* MEMBER guest_##tag##_end_thin(const SmallString<Unit>* s,Size* out){*out=small_element(s,s->size);return out;}
SMALL_ELEMENTS(D,unsigned char)
SMALL_ELEMENTS(W,unsigned short)
EXPORT void* MEMBER guest_string_allocator(const void*,void* out){return out;}
