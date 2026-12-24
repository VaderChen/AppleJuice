// VC11 起串流物件的建構、初始化與解構。條件都在改動物件之前檢查；任一項不符就把整個呼叫交回原宿主服務。
// 表格由載入器填入後設為唯讀，順序見 msvcp_stream_lifetime.hpp。
#include "msvcp_ios_base_layout.hpp"
EXPORT __attribute__((section(".rdata"))) const volatile Size stream_life_fields[3][5]{};
EXPORT __attribute__((section(".rdata"))) const volatile Size stream_life_hosts[3][15]{};
EXPORT __attribute__((section(".rdata"))) const volatile Size stream_life_heap[2]{};
EXPORT __attribute__((section(".rdata"))) const volatile Size stream_life_initialize_host{};
EXPORT Size MEMBER stream_life_retain(Size facet){
    __atomic_fetch_add(reinterpret_cast<unsigned*>(facet+sizeof(Size)),1U,__ATOMIC_ACQ_REL);return 0;
}
// 計數歸零時回傳物件，由呼叫端以虛擬刪除解構；已經是零則維持不變。
EXPORT Size MEMBER stream_life_release(Size facet){
    auto* refs=reinterpret_cast<unsigned*>(facet+sizeof(Size));
    auto old=__atomic_load_n(refs,__ATOMIC_ACQUIRE);
    while(old && !__atomic_compare_exchange_n(refs,&old,old-1,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)){}
    return old>1?0:facet;
}
namespace {
template<unsigned ver> struct StreamLife {
    static constexpr Size p=sizeof(Size),part=ver==140?p:0;
    static constexpr unsigned row=ver==110?0:ver==120?1:2;
    static constexpr x64arm::msvcp_ios::Layout layout{sizeof(Size),ver};
    using Mem=DirectIosFormat;
    static Size allocate(Size bytes){return reinterpret_cast<Size (__cdecl *)(Size)>(stream_life_heap[0])(bytes);}
    static void release_memory(Size at){reinterpret_cast<void (__cdecl *)(Size)>(stream_life_heap[1])(at);}
    // 全域語系不是 classic 時儲存格為零。classic 由執行階段持有，讀出後不會被釋放。
    static Size global(){return Mem::pointer(stream_life_fields[row][0]);}
    static bool drop(Size imp){
        if(Mem::pointer(imp)!=stream_life_fields[row][1])return false;
        auto* refs=reinterpret_cast<unsigned*>(imp+p);
        auto old=__atomic_load_n(refs,__ATOMIC_ACQUIRE);
        while(old>1)if(__atomic_compare_exchange_n(refs,&old,old-1,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))return true;
        return false;
    }
    static Size make_locale(Size imp){
        const Size at=allocate(part+p);
        if(!at)return 0;
        if(part)Mem::put_pointer(at,0);
        Mem::put_pointer(at+part,imp);
        stream_life_retain(imp);
        return at;
    }
    static bool drop_locale(Size at){
        if(!at)return true;
        const Size imp=Mem::pointer(at+part);
        if(imp && !drop(imp))return false;
        release_memory(at);
        return true;
    }
    static bool base_init(Size self){
        const Size imp=global(),loc=imp?make_locale(imp):0;
        if(!loc)return false;
        Mem::put_pointer(self+x64arm::msvcp_ios::standard_slot(layout),0);
        Mem::put_count(self+layout.state(),0);Mem::put_count(self+layout.state()+4,0);
        Mem::put_count(self+layout.flags(),0x201);
        Mem::put_number(self+layout.precision(),layout.count_bytes(),6);
        Mem::put_number(self+layout.width(),layout.count_bytes(),0);
        Mem::put_pointer(self+x64arm::msvcp_ios::word_head(layout),0);
        Mem::put_pointer(self+x64arm::msvcp_ios::event_head(layout),0);
        Mem::put_pointer(self+layout.locale(),loc);
        return true;
    }
    static bool init(Size self,Size buffer,bool standard,unsigned kind){
        if(standard)return false;
        // 內建 ctype 的 widen(' ') 固定是空白；自訂 facet 可由客體觀察，交給宿主呼叫。
        const Size imp=global();
        if(!imp || !insert_builtin(insert_facet(imp,insert_facets[row][kind][0]),insert_facets[row][kind]+3,1) || !base_init(self))return false;
        Mem::put_pointer(self+layout.buffer(),buffer);Mem::put_pointer(self+layout.tie(),0);
        if(kind)*reinterpret_cast<unsigned short*>(self+layout.fill())=' ';
        else *reinterpret_cast<unsigned char*>(self+layout.fill())=' ';
        if(!buffer)Mem::put_count(self+layout.state(),4);
        return true;
    }
    static bool destroy(Size self,bool restore){
        if(Mem::pointer(self+x64arm::msvcp_ios::standard_slot(layout)) || Mem::pointer(self+x64arm::msvcp_ios::word_head(layout)) ||
           Mem::pointer(self+x64arm::msvcp_ios::event_head(layout)) || !drop_locale(Mem::pointer(self+layout.locale())))return false;
        if(restore)Mem::put_pointer(self,ios_base_tables[6+row]);
        Mem::put_pointer(self+layout.locale(),0);
        return true;
    }
    static bool buffer_create(Size self,unsigned kind){
        const Size imp=global(),loc=imp?make_locale(imp):0;
        if(!loc)return false;
        Mem::put_pointer(self,stream_life_fields[row][2+kind]);
        stream_cursor<1,false>(self).reset();
        Mem::put_pointer(self+buffer_locale,loc);
        return true;
    }
    static bool buffer_destroy(Size self,unsigned kind){
        if(!drop_locale(Mem::pointer(self+buffer_locale)))return false;
        Mem::put_pointer(self,stream_life_fields[row][2+kind]);
        Mem::put_pointer(self+buffer_locale,0);
        return true;
    }
    static constexpr Size buffer_locale=x64arm::msvcp_streambuf::Layout{sizeof(Size),false}.locale();
};
}
#define STREAM_LIFE_HOST(row,slot,...) reinterpret_cast<__VA_ARGS__>(stream_life_hosts[row][slot])
#define STREAM_LIFE_KIND(ver,row,k) \
    EXPORT Size MEMBER stream_buffer##ver##_##k##_construct(Size s){ \
        return StreamLife<ver>::buffer_create(s,k)?s:STREAM_LIFE_HOST(row,k,Size (MEMBER *)(Size))(s);} \
    EXPORT void MEMBER stream_buffer##ver##_##k##_destroy(Size s){ \
        if(!StreamLife<ver>::buffer_destroy(s,k))STREAM_LIFE_HOST(row,3+k,void (MEMBER *)(Size))(s);} \
    EXPORT void MEMBER typed_ios##ver##_##k##_init(Size s,Size b,bool standard){ \
        if(!StreamLife<ver>::init(s,b,standard,k))STREAM_LIFE_HOST(row,6+k,void (MEMBER *)(Size,Size,bool))(s,b,standard);} \
    EXPORT void MEMBER typed_ios##ver##_##k##_destroy(Size s){ \
        if(!StreamLife<ver>::destroy(s,true))STREAM_LIFE_HOST(row,9+k,void (MEMBER *)(Size))(s);}
#define STREAM_LIFE(ver,row) STREAM_LIFE_KIND(ver,row,0) STREAM_LIFE_KIND(ver,row,1) STREAM_LIFE_KIND(ver,row,2) \
    EXPORT void MEMBER ios_base##ver##_init(Size s){ \
        if(!StreamLife<ver>::base_init(s))STREAM_LIFE_HOST(row,12,void (MEMBER *)(Size))(s);} \
    EXPORT void MEMBER ios_base##ver##_destroy(Size s){ \
        if(!StreamLife<ver>::destroy(s,true))STREAM_LIFE_HOST(row,13,void (MEMBER *)(Size))(s);} \
    EXPORT void __cdecl ios_base##ver##_cleanup(Size s){ \
        if(!StreamLife<ver>::destroy(s,false))STREAM_LIFE_HOST(row,14,void (__cdecl *)(Size))(s);}
STREAM_LIFE(110,0) STREAM_LIFE(120,1) STREAM_LIFE(140,2)
#undef STREAM_LIFE
#undef STREAM_LIFE_KIND
#undef STREAM_LIFE_HOST
// 串流建構子共用的初始化。index 為 msvcp_iostream::class_index（每版九個），flags 的位元 0 是標準串流、位元 1 是持有虛擬基底。
EXPORT void __cdecl stream_life_initialize(Size ios,Size source,unsigned index,unsigned flags){
    const unsigned version=index/9,kind=index%3;
    const bool standard=(flags&1U)!=0;
    if(version==6?StreamLife<110>::init(ios,source,standard,kind):version==7?StreamLife<120>::init(ios,source,standard,kind):
       version==8 && StreamLife<140>::init(ios,source,standard,kind))return;
    reinterpret_cast<void (__cdecl *)(Size,Size,unsigned,unsigned)>(stream_life_initialize_host)(ios,source,index,flags);
}
