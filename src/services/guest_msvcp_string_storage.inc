// 處理中的物件仍在客體。更換配置時經私有 IAT 直接進入同一個宿主儲存服務。
#include "msvcp_string_storage.hpp"
extern "C" void (*const string_length_error)() asm("__imp_?_Xlen@std@@YAXXZ");
extern "C" __declspec(dllimport) void __cdecl free(void*);
#ifdef __i386__
#define COW_COPY_ABI "AAEXI@Z"
#define SMALL_GROW_ABI "IAE_NI_N@Z"
#else
#define COW_COPY_ABI "AEAAX_K@Z"
#define SMALL_GROW_ABI "IEAA_N_K_N@Z"
#endif
template<class Unit> struct HeapCalls;
#define HEAP_CALLS(tag,Unit,code) \
    using tag##Copy=void (MEMBER *)(void*,Size); \
    using tag##Grow=bool (MEMBER *)(void*,Size,bool); \
    extern "C" tag##Copy const tag##_copy asm("__imp_?_Copy@" X64ARM_MSVC_STRING_CLASS(code) COW_COPY_ABI); \
    extern "C" tag##Grow const tag##_grow asm("__imp_?_Grow@" X64ARM_MSVC_STRING_CLASS(code) SMALL_GROW_ABI); \
    template<> struct HeapCalls<Unit>{ \
        static void cow(void* s,Size n){tag##_copy(s,n);} \
        static void small(void* s,Size n){(void)tag##_grow(s,n,false);} \
    };
HEAP_CALLS(D,unsigned char,"D")
HEAP_CALLS(W,unsigned short,"G")

template<class Unit> struct DirectStringMemory {
    using Word=Size;
    static constexpr Word word_bytes=sizeof(Word),width=sizeof(Unit),largest=~Word{0};
    static Word word(Word at){return *reinterpret_cast<Word*>(at);}
    static void put_word(Word at,Word n){*reinterpret_cast<Word*>(at)=n;}
    static unsigned byte(Word at){return *reinterpret_cast<unsigned char*>(at);}
    static void put_byte(Word at,unsigned n){*reinterpret_cast<unsigned char*>(at)=static_cast<unsigned char>(n);}
    static unsigned unit(Word at){return *reinterpret_cast<Unit*>(at);}
    static void put_unit(Word at,unsigned n){*reinterpret_cast<Unit*>(at)=static_cast<Unit>(n);}
    static void fill(Word at,Word count,unsigned value){
        auto* out=reinterpret_cast<Unit*>(at);
        for(Word i=0;i<count;++i)out[i]=static_cast<Unit>(value);
    }
    static void move(Word dst,Word src,Word bytes){move_guest_bytes(dst,src,bytes);}
    static void release(Word at){free(reinterpret_cast<void*>(at));}
    static void relocate(Word at,Word n,bool shared){
        if(shared)HeapCalls<Unit>::cow(reinterpret_cast<void*>(at),n);
        else HeapCalls<Unit>::small(reinterpret_cast<void*>(at),n);
    }
    [[noreturn]] static void length_error(){string_length_error();__builtin_unreachable();}
    [[noreturn]] static void range_error(){::range_error();__builtin_unreachable();}
};
template<class Unit,bool shared> static auto writable_string(Size self){
    static DirectStringMemory<Unit> direct;
    return x64arm::msvcp_string_storage::String<shared,DirectStringMemory<Unit>>{direct,self};
}

#define CONSTRUCTORS(tag,Unit,shared) \
    EXPORT Size MEMBER guest_##tag##_construct_empty_allocator(Size s,Size){writable_string<Unit,shared>(s).initialize();return s;} \
    EXPORT Size MEMBER guest_##tag##_construct_string(Size s,Size src){auto v=writable_string<Unit,shared>(s);v.initialize();v.assign_slice(src,0,~Size{0});return s;} \
    EXPORT Size MEMBER guest_##tag##_construct_substring_allocator(Size s,Size src,Size pos,Size n,Size){auto v=writable_string<Unit,shared>(s);v.initialize();v.assign_slice(src,pos,n);return s;} \
    EXPORT Size MEMBER guest_##tag##_construct_text_allocator(Size s,Size src,Size){auto v=writable_string<Unit,shared>(s);v.initialize();v.assign_text(src);return s;} \
    EXPORT Size MEMBER guest_##tag##_construct_span_allocator(Size s,Size src,Size n,Size){auto v=writable_string<Unit,shared>(s);v.initialize();v.assign_span(src,n);return s;} \
    EXPORT Size MEMBER guest_##tag##_construct_fill_allocator(Size s,Size n,Unit value,Size){auto v=writable_string<Unit,shared>(s);v.initialize();v.assign_fill(n,value);return s;}
#define STORAGE_METHODS(tag,Unit,shared) \
    CONSTRUCTORS(tag,Unit,shared) \
    EXPORT Size MEMBER guest_##tag##_destroy(Size s){writable_string<Unit,shared>(s).tidy(true);return s;} \
    EXPORT void MEMBER guest_##tag##_tidy_empty(Size s,bool built){writable_string<Unit,shared>(s).tidy(built);} \
    EXPORT bool MEMBER guest_##tag##_grow(Size s,Size n,bool trim){return writable_string<Unit,shared>(s).grow(n,trim);} \
    EXPORT void MEMBER guest_##tag##_eos(Size s,Size n){writable_string<Unit,shared>(s).eos(n);} \
    EXPORT void MEMBER guest_##tag##_reserve(Size s,Size n){writable_string<Unit,shared>(s).reserve(n);} \
    EXPORT void MEMBER guest_##tag##_resize(Size s,Size n){writable_string<Unit,shared>(s).resize(n,0);} \
    EXPORT void MEMBER guest_##tag##_resize_char(Size s,Size n,Unit c){writable_string<Unit,shared>(s).resize(n,c);} \
    EXPORT void MEMBER guest_##tag##_swap(Size s,Size other){writable_string<Unit,shared>(s).swap(other);}
#define COW_STORAGE(tag,Unit) \
    STORAGE_METHODS(cow_##tag,Unit,true) \
    EXPORT void MEMBER guest_cow_##tag##_construct_empty(Size s){writable_string<Unit,true>(s).initialize();} \
    EXPORT Size MEMBER guest_cow_##tag##_construct_range_allocator(Size s,Size begin,Size end,Size){auto v=writable_string<Unit,true>(s);v.initialize();v.assign_range(begin,end);return s;} \
    EXPORT void MEMBER guest_cow_##tag##_copy_capacity(Size s,Size n){writable_string<Unit,true>(s).copy_capacity(n);}
#define SMALL_STORAGE(tag,Unit) \
    STORAGE_METHODS(tag,Unit,false) \
    EXPORT Size MEMBER guest_##tag##_construct_empty(Size s){return guest_##tag##_construct_empty_allocator(s,0);} \
    EXPORT Size MEMBER guest_##tag##_construct_fill(Size s,Size n,Unit c){return guest_##tag##_construct_fill_allocator(s,n,c,0);} \
    EXPORT Size MEMBER guest_##tag##_construct_substring(Size s,Size src,Size pos,Size n){return guest_##tag##_construct_substring_allocator(s,src,pos,n,0);} \
    EXPORT Size MEMBER guest_##tag##_construct_text(Size s,Size src){return guest_##tag##_construct_text_allocator(s,src,0);} \
    EXPORT Size MEMBER guest_##tag##_construct_span(Size s,Size src,Size n){return guest_##tag##_construct_span_allocator(s,src,n,0);} \
    EXPORT Size MEMBER guest_##tag##_construct_range(Size s,Size first,Size last){auto v=writable_string<Unit,false>(s);v.initialize();v.assign_range(first,last);return s;} \
    EXPORT Size MEMBER guest_##tag##_construct_iterators(Size s,CheckedIterator first,CheckedIterator last){ \
        auto v=writable_string<Unit,false>(s);v.initialize();v.assign_iterators(first.owner,first.position,last.owner,last.position);return s;} \
    EXPORT void MEMBER guest_##tag##_tidy(Size s,bool built,Size keep){writable_string<Unit,false>(s).tidy(built,keep);} \
    EXPORT void MEMBER guest_##tag##_copy_capacity(Size s,Size n,Size keep){writable_string<Unit,false>(s).copy_capacity(n,keep);} \
    EXPORT void MEMBER guest_##tag##_fill_at(Size s,Size pos,Size n,Unit value){writable_string<Unit,false>(s).fill_at(pos,n,value);} \
    EXPORT void MEMBER guest_##tag##_clear(Size s){writable_string<Unit,false>(s).eos(0);} \
    EXPORT void MEMBER guest_##tag##_push(Size s,Unit value){writable_string<Unit,false>(s).push(value);}
COW_STORAGE(D,unsigned char)
COW_STORAGE(W,unsigned short)
SMALL_STORAGE(D,unsigned char)
SMALL_STORAGE(W,unsigned short)

#include "msvcp_legacy_locale_compare.hpp"
EXPORT Size MEMBER locale_name_shared(const Size* locale,Size out){
    return guest_cow_D_construct_string(out,*locale+x64arm::msvcp_legacy_locale::name_offset(sizeof(Size)));
}
EXPORT Size MEMBER locale_name_small(const Size* locale,Size out){
    return guest_D_construct_string(out,*locale+x64arm::msvcp_legacy_locale::name_offset(sizeof(Size)));
}
