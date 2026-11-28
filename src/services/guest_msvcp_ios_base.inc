#include "msvcp_ios_base_layout.hpp"
// 各 CRT 擁有自己的 PE 虛擬函式表，成員函式由客體直接讀取其位址。
EXPORT const volatile Size ios_base_tables[9]={};
static void retain_ios_locale(Size facet){
    auto* refs=reinterpret_cast<Size*>(facet)+1;
    auto old=__atomic_load_n(refs,__ATOMIC_ACQUIRE);
    while(old!=~Size{} && !__atomic_compare_exchange_n(refs,&old,old+1,false,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)){}
}
template<unsigned version,unsigned slot,bool copy> static Size construct_ios_base(Size target,Size source){
    if constexpr(copy){
        constexpr x64arm::msvcp_ios::Layout layout{sizeof(Size),version};
        x64arm::msvcp_ios::construct_copy(DirectIosFormat{},target,source,layout,retain_ios_locale);
    }
    DirectIosFormat::put_pointer(target,ios_base_tables[slot]);
    return target;
}
#define IOS_BASE_CTOR(ver,slot) EXPORT Size MEMBER ios_base##ver##_construct(Size s){return construct_ios_base<ver,slot,false>(s,0);}
#define IOS_BASE_COPY(ver,slot) EXPORT Size MEMBER ios_base##ver##_copy(Size s,Size rhs){return construct_ios_base<ver,slot,true>(s,rhs);}
#define IOS_BASE_LEGACY(ver,slot) IOS_BASE_CTOR(ver,slot) IOS_BASE_COPY(ver,slot)
IOS_BASE_LEGACY(60,0)
#ifdef __i386__
IOS_BASE_LEGACY(70,1)
IOS_BASE_LEGACY(71,2)
#endif
IOS_BASE_LEGACY(80,3)
IOS_BASE_LEGACY(90,4)
IOS_BASE_LEGACY(100,5)
IOS_BASE_CTOR(110,6)
IOS_BASE_CTOR(120,7)
IOS_BASE_CTOR(140,8)
#undef IOS_BASE_LEGACY
#undef IOS_BASE_COPY
#undef IOS_BASE_CTOR

// _Lockit 放在各客體執行緒自己的堆疊，等待串流鎖時可交還排程器。
extern "C" __declspec(dllimport) void __cdecl RegisterStandardStream(Size,unsigned);
EXPORT void __cdecl ios_base_register_locked(Size self,unsigned version,Size acquire,Size release){
    int lock=0;
    using Lock=void (MEMBER *)(int*);
    using LockKind=void (MEMBER *)(int*,int);
    if(version==60)reinterpret_cast<Lock>(acquire)(&lock);
    else reinterpret_cast<LockKind>(acquire)(&lock,2);
    RegisterStandardStream(self,version);
    reinterpret_cast<Lock>(release)(&lock);
}

#include "msvcp_basic_ios.hpp"
// 每個 CRT 的三張型別表及共用 ctype 查找入口，由載入器寫入後設為唯讀。
EXPORT const volatile Size typed_ios_dispatch[9][4]={};
template<unsigned kind> struct IosChar {using Type=unsigned short;};
template<> struct IosChar<0>{using Type=unsigned char;};
template<unsigned version,unsigned row,unsigned kind,bool narrow> static unsigned typed_convert(Size self,unsigned c,unsigned fallback){
    using Lookup=Size (__cdecl *)(Size,unsigned);
    const auto facet=reinterpret_cast<Lookup>(typed_ios_dispatch[row][3])(self,kind);
    if constexpr(version==60 && kind==0)return c&255U;
    constexpr unsigned slot=x64arm::msvcp_basic_ios::conversion_slot(version,kind,narrow);
    const auto fn=reinterpret_cast<Size**>(facet)[0][slot];
    using Unit=typename IosChar<kind>::Type;
    if constexpr(narrow)return reinterpret_cast<unsigned char (MEMBER *)(Size,Unit,unsigned char)>(fn)(facet,static_cast<Unit>(c),static_cast<unsigned char>(fallback));
    else return reinterpret_cast<Unit (MEMBER *)(Size,unsigned char)>(fn)(facet,static_cast<unsigned char>(c));
}
#define TYPED_IOS(ver,row,k) \
    EXPORT Size MEMBER typed_ios##ver##_##k##_construct(Size s){x64arm::msvcp_basic_ios::construct_default(DirectIosFormat{},s,{sizeof(Size),ver},k?2:1,typed_ios_dispatch[row][k]);return s;} \
    EXPORT unsigned MEMBER typed_ios##ver##_##k##_widen(Size s,unsigned c){return typed_convert<ver,row,k,false>(s,c,0);} \
    EXPORT unsigned MEMBER typed_ios##ver##_##k##_narrow(Size s,unsigned c,unsigned f){return typed_convert<ver,row,k,true>(s,c,f);}
#define TYPED_IOS_ALL(ver,row) TYPED_IOS(ver,row,0) TYPED_IOS(ver,row,1) TYPED_IOS(ver,row,2)
TYPED_IOS(60,0,0) TYPED_IOS(60,0,1)
#ifdef __i386__
TYPED_IOS_ALL(70,1) TYPED_IOS_ALL(71,2)
#endif
TYPED_IOS_ALL(80,3) TYPED_IOS_ALL(90,4) TYPED_IOS_ALL(100,5) TYPED_IOS_ALL(110,6)
TYPED_IOS_ALL(120,7) TYPED_IOS_ALL(140,8)
#undef TYPED_IOS
#undef TYPED_IOS_ALL
template<unsigned kind> static Size copy_ios60(Size self,Size rhs){
    constexpr x64arm::msvcp_ios::Layout layout{sizeof(Size),60};
    construct_ios_base<60,0,true>(self,rhs);
    x64arm::msvcp_ios::after_copyfmt(DirectIosFormat{},self,rhs,layout,x64arm::msvcp_ios::CopyFormat::AssignTyped,kind?2:1);
    DirectIosFormat::put_pointer(self,typed_ios_dispatch[0][kind]);
    return self;
}
EXPORT Size MEMBER typed_ios60_0_copy(Size s,Size rhs){return copy_ios60<0>(s,rhs);}
EXPORT Size MEMBER typed_ios60_1_copy(Size s,Size rhs){return copy_ios60<1>(s,rhs);}

// VC11 透過兩個空虛函式迫使編譯器產生虛擬基底的 this 調整；函式本體不存取物件。
EXPORT void MEMBER typed_ios_vtordisp(Size){}

// 複製 locale 時，VC6 的物件內嵌於串流；VC11 起由 facet 的虛擬方法管理參考。
template<unsigned ver> static Size get_ios_locale(Size self,Size out){
    constexpr x64arm::msvcp_ios::Layout layout{sizeof(Size),ver};
    constexpr unsigned offset=ver==140?sizeof(Size):0;
    const auto locale=x64arm::msvcp_ios::format_locale(DirectIosFormat{},self,layout);
    const auto imp=DirectIosFormat::pointer(locale+offset);
    if constexpr(offset)DirectIosFormat::put_pointer(out,0);
    DirectIosFormat::put_pointer(out+offset,imp);
    if constexpr(ver>=110){
        using Retain=void (MEMBER *)(Size);
        reinterpret_cast<Retain>(DirectIosFormat::pointer(DirectIosFormat::pointer(imp)+sizeof(Size)))(imp);
    }else retain_ios_locale(imp);
    return out;
}
#define GET_IOS_LOCALE(ver) EXPORT Size MEMBER ios_getloc##ver(Size self,Size out){return get_ios_locale<ver>(self,out);}
GET_IOS_LOCALE(60)
#ifdef __i386__
GET_IOS_LOCALE(70)
#endif
GET_IOS_LOCALE(71)
GET_IOS_LOCALE(100)
GET_IOS_LOCALE(110)
GET_IOS_LOCALE(140)
#undef GET_IOS_LOCALE

// pubimbue 的按值回傳物件位於客體堆疊。回傳其參考讓呼叫端解構。
EXPORT Size __cdecl ios_buffer_imbue(Size buffer,Size locale,Size method,unsigned field){
    Size previous[2];
    using Imbue=Size (MEMBER *)(Size,Size*,Size);
    reinterpret_cast<Imbue>(method)(buffer,previous,locale);
    return previous[field];
}
