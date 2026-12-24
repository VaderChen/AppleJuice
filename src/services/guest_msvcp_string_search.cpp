/* VC6 共用計數字串與 VC7～9 短字串的唯讀操作，由 resident AOT 執行。 */
#include "msvcp_string_search.hpp"
#include "msvcp_string_compare.hpp"
#include "msvcp_string_abi.hpp"

using Size=__SIZE_TYPE__;
using x64arm::msvcp_string_search::Mode;
#if defined(__i386__)
#define MEMBER __attribute__((thiscall))
#else
#define MEMBER
#endif
#define EXPORT extern "C" __declspec(dllexport)

// 字串與串流共用可重疊的客體複製；只碰觸實際要求的位元組。
static inline void move_guest_bytes(Size dst,Size src,Size bytes){
    if(dst==src)return;
    auto* out=reinterpret_cast<unsigned char*>(dst);
    const auto* in=reinterpret_cast<const unsigned char*>(src);
    if(dst>src && dst-src<bytes){while(bytes){--bytes;out[bytes]=in[bytes];}}
    else for(Size i=0;i<bytes;++i)out[i]=in[i];
}

template<typename Unit> struct SharedString {
    void* allocator;
    const Unit* pointer;
    Size size,capacity;
    const Unit* data() const {return pointer;}
};
template<typename Unit> struct SmallString {
    void* allocator;
    union {Unit local[16/sizeof(Unit)];const Unit* pointer;};
    Size size,capacity;
    const Unit* data() const {return capacity<16/sizeof(Unit)?local:pointer;}
};

#if defined(__i386__)
#define VC6_CONST_POINTER "PB"
#else
#define VC6_CONST_POINTER "PEB"
#endif
// 直接讀取匯入槽，讓兩個 getter、_Nullstr 及客體資料匯入得到同一個位址。
extern "C" const unsigned char* const empty_char asm("__imp_" X64ARM_VC6_EMPTY_STORAGE("D",VC6_CONST_POINTER));
extern "C" const unsigned short* const empty_word asm("__imp_" X64ARM_VC6_EMPTY_STORAGE("G",VC6_CONST_POINTER));

#define SHARED_ACCESS(tag, Unit, empty_cell) \
    EXPORT Size MEMBER guest_cow_##tag##_size(const SharedString<Unit>* s){return s->size;} \
    EXPORT Size MEMBER guest_cow_##tag##_capacity(const SharedString<Unit>* s){return s->capacity;} \
    EXPORT unsigned char MEMBER guest_cow_##tag##_empty(const SharedString<Unit>* s){return s->size==0;} \
    EXPORT Size MEMBER guest_cow_##tag##_maximum(const SharedString<Unit>*){ \
        return x64arm::msvcp_string_abi::maximum(~Size{0},sizeof(Unit),true);} \
    EXPORT const Unit* MEMBER guest_cow_##tag##_data(const SharedString<Unit>* s){return s->pointer?s->pointer:empty_cell;} \
    EXPORT const Unit* guest_cow_##tag##_nullstr(){return empty_cell;}
SHARED_ACCESS(D,unsigned char,empty_char)
SHARED_ACCESS(W,unsigned short,empty_word)

extern "C" __declspec(dllimport) void __cdecl _invalid_parameter(const void*,const void*,const void*,unsigned,Size);
struct CheckedIterator {Size owner,position;};
static Size checked_distance(CheckedIterator end,CheckedIterator begin,unsigned width){
    if(end.owner!=begin.owner || (!end.owner && end.position)){
        _invalid_parameter(nullptr,nullptr,nullptr,0,0);
        return 0;
    }
    return x64arm::msvcp_string_abi::distance(end.position,begin.position,width);
}
#define POINTER_ACCESS(tag, Unit) \
    EXPORT Size guest_##tag##_sum(Size p,Size count){return p?p+count*sizeof(Unit):0;} \
    EXPORT Size MEMBER guest_##tag##_refcount(const void*,Size p){return p-1;} \
    EXPORT Size guest_##tag##_distance(Size end,Size begin){return x64arm::msvcp_string_abi::distance(end,begin,sizeof(Unit));} \
    EXPORT Size guest_##tag##_checked_distance(CheckedIterator end,CheckedIterator begin){return checked_distance(end,begin,sizeof(Unit));}
POINTER_ACCESS(D,unsigned char)
POINTER_ACCESS(W,unsigned short)

template<typename Unit> static inline Size terminated_length(const Unit* text){
    Size i=0;
    while(text[i])++i;
    return i;
}
template<Mode mode,typename String,typename Unit>
static inline Size search(const String* self,const Unit* needle,Size pos,Size count){
    const Unit* data=self->data();
    return x64arm::msvcp_string_search::locate(mode,self->size,pos,count,
        [data](Size i){return data[i];},[needle](Size i){return needle[i];});
}

#define SEARCH_INPUTS(prefix, String, Unit, name, mode) \
    EXPORT Size MEMBER guest_##prefix##_##name##_text(const String<Unit>* s,const Unit* p,Size pos){ \
        return search<Mode::mode>(s,p,pos,terminated_length(p));} \
    EXPORT Size MEMBER guest_##prefix##_##name##_span(const String<Unit>* s,const Unit* p,Size pos,Size count){ \
        return search<Mode::mode>(s,p,pos,count);} \
    EXPORT Size MEMBER guest_##prefix##_##name##_string(const String<Unit>* s,const String<Unit>* p,Size pos){ \
        return search<Mode::mode>(s,p->data(),pos,p->size);} \
    EXPORT Size MEMBER guest_##prefix##_##name##_character(const String<Unit>* s,Unit c,Size pos){ \
        return search<Mode::mode>(s,&c,pos,1);}
#define SEARCH_SET(prefix, String, Unit) \
    SEARCH_INPUTS(prefix,String,Unit,find,Find) \
    SEARCH_INPUTS(prefix,String,Unit,rfind,RFind) \
    SEARCH_INPUTS(prefix,String,Unit,first_of,FirstOf) \
    SEARCH_INPUTS(prefix,String,Unit,last_of,LastOf) \
    SEARCH_INPUTS(prefix,String,Unit,first_not_of,FirstNotOf) \
    SEARCH_INPUTS(prefix,String,Unit,last_not_of,LastNotOf)
SEARCH_SET(D,SmallString,unsigned char)
SEARCH_SET(W,SmallString,unsigned short)
SEARCH_SET(cow_D,SharedString,unsigned char)
SEARCH_SET(cow_W,SharedString,unsigned short)

// 此 IAT 槽指向引擎內建的 _Xran。僅子字串起點越界時離開常駐路徑。
extern "C" void (*const range_error)() asm("__imp_?_Xran@std@@YAXXZ");
#include "guest_msvcp_string_element.inc"
#include "guest_msvcp_string_storage.inc"
#include "guest_msvcp_streambuf_cursor.inc"
#include "guest_msvcp_streambuf_position.inc"
#include "guest_msvcp_streambuf_io.inc"
#include "guest_msvcp_ios_access.inc"
#include "guest_msvcp_string_stream.inc"
#include "guest_msvcp_stringbuf.inc"
#include "guest_msvcp_ios_state.inc"
#include "guest_msvcp_ios_transfer.inc"
#include "guest_msvcp_ios_words.inc"
#include "guest_msvcp_ios_base.inc"
#include "guest_msvcp_stream_insert.inc"
#include "guest_msvcp_stream_lifetime.inc"
template<typename Unit> struct View {const Unit* data;Size size;};
template<typename Unit> static View<Unit> slice(View<Unit> s,Size at,Size count){
    if(at>s.size){range_error();__builtin_unreachable();}
    if(at)s.data+=at;
    s.size-=at;
    if(count<s.size)s.size=count;
    return s;
}
template<template<typename> class String,typename Unit> static View<Unit> view(const String<Unit>* s){
    return {s->data(),s->size};
}
template<typename Unit> static View<Unit> view(const Unit* text){return {text,terminated_length(text)};}
template<typename Unit> __attribute__((noinline)) static int compare(View<Unit> a,View<Unit> b){
    return x64arm::msvcp_string_compare::order(a.size,b.size,
        [&](Size i){return a.data[i];},[&](Size i){return b.data[i];});
}
#define MEMBER_COMPARE(prefix,String,Unit) \
    EXPORT int MEMBER guest_##prefix##_compare_text(const String<Unit>* s,const Unit* p){return compare(view(s),view(p));} \
    EXPORT int MEMBER guest_##prefix##_compare_string(const String<Unit>* s,const String<Unit>* p){return compare(view(s),view(p));} \
    EXPORT int MEMBER guest_##prefix##_compare_part_text(const String<Unit>* s,Size at,Size n,const Unit* p){ \
        const auto rhs=view(p);return compare(slice(view(s),at,n),rhs);} \
    EXPORT int MEMBER guest_##prefix##_compare_part_span(const String<Unit>* s,Size at,Size n,const Unit* p,Size count){ \
        return compare(slice(view(s),at,n),View<Unit>{p,count});} \
    EXPORT int MEMBER guest_##prefix##_compare_part_string(const String<Unit>* s,Size at,Size n,const String<Unit>* p){ \
        return compare(slice(view(s),at,n),view(p));} \
    EXPORT int MEMBER guest_##prefix##_compare_part_substring(const String<Unit>* s,Size at,Size n,const String<Unit>* p,Size pos,Size count){ \
        const auto rhs=slice(view(p),pos,count);return compare(slice(view(s),at,n),rhs);}
#define RELATION(prefix,String,Unit,name,op) \
    EXPORT unsigned char guest_##prefix##_##name##_string(const String<Unit>* a,const String<Unit>* b){return compare(view(a),view(b)) op 0;} \
    EXPORT unsigned char guest_##prefix##_##name##_text(const String<Unit>* a,const Unit* b){return compare(view(a),view(b)) op 0;} \
    EXPORT unsigned char guest_##prefix##_##name##_text_lhs(const Unit* a,const String<Unit>* b){return compare(view(a),view(b)) op 0;}
#define COMPARES(prefix,String,Unit) \
    MEMBER_COMPARE(prefix,String,Unit) \
    RELATION(prefix,String,Unit,equal,==) RELATION(prefix,String,Unit,not_equal,!=) \
    RELATION(prefix,String,Unit,less,<) RELATION(prefix,String,Unit,greater,>) \
    RELATION(prefix,String,Unit,less_equal,<=) RELATION(prefix,String,Unit,greater_equal,>=)
COMPARES(D,SmallString,unsigned char)
COMPARES(W,SmallString,unsigned short)
COMPARES(cow_D,SharedString,unsigned char)
COMPARES(cow_W,SharedString,unsigned short)
