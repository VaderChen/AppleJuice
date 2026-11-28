#include "crt_classic_mask.h"

namespace {
using Mask = unsigned short;
using Wide = unsigned short;
struct ClassicMasks {
    Mask cells[256]{};
    constexpr ClassicMasks() {
        for (unsigned i=0; i<256; ++i) cells[i]=crt_classic_mask(i);
    }
};
struct OldCategory { unsigned lcid, page; const Mask* table; int owns_table; };
struct NewCategory { unsigned page; const Mask* table; int owns_table; const Wide* name; };
template<class Category> struct ByteFacet { void* vptr; __SIZE_TYPE__ references; Category category; };
static_assert(__builtin_offsetof(NewCategory,name)==3*sizeof(void*));
static_assert(__builtin_offsetof(ByteFacet<OldCategory>, category.table)==2*sizeof(void*)+8);
static_assert(__builtin_offsetof(ByteFacet<NewCategory>, category.table)==3*sizeof(void*));
}
using Method = void (*)();
struct CtypeTables {
    ClassicMasks classic;
    volatile const Mask latin1[256];
    Method routines[2][6];
};
static_assert(__builtin_offsetof(CtypeTables,latin1)==512 && __builtin_offsetof(CtypeTables,routines)==1024);
EXPORT __attribute__((section(".rdata"))) const CtypeTables guest_ctype_classic_masks;
EXPORT const Mask* guest_ctype_classic_table() { return guest_ctype_classic_masks.classic.cells; }

template<class Category>
static const Mask* byte_table(const ByteFacet<Category>* self) {
    const auto* table=self->category.table;
    return table ? table : guest_ctype_classic_masks.classic.cells;
}
template<class Category>
static const char* classify_bytes(const ByteFacet<Category>* self,const char* first,const char* last,Mask* out) {
    const auto* table=byte_table(self);
    while (first<last) *out++=table[static_cast<unsigned char>(*first++)];
    return last;
}
template<bool Match,class Category>
static const char* scan_bytes(const ByteFacet<Category>* self,Mask mask,const char* first,const char* last) {
    const auto* table=byte_table(self);
    while (first<last && ((table[static_cast<unsigned char>(*first)] & mask)!=0)!=Match) ++first;
    return first;
}
#define BYTE_CLASSIFICATION(suffix, Category) \
    EXPORT const Mask* MEMBER guest_ctype_table_##suffix(const ByteFacet<Category>* self) {return byte_table(self);} \
    EXPORT bool MEMBER guest_ctype_is_##suffix(const ByteFacet<Category>* self,Mask mask,char c) {return (byte_table(self)[static_cast<unsigned char>(c)] & mask)!=0;} \
    EXPORT const char* MEMBER guest_ctype_range_##suffix(const ByteFacet<Category>* self,const char* first,const char* last,Mask* out) {return classify_bytes(self,first,last,out);} \
    EXPORT const char* MEMBER guest_ctype_scan_is_##suffix(const ByteFacet<Category>* self,Mask mask,const char* first,const char* last) {return scan_bytes<true>(self,mask,first,last);} \
    EXPORT const char* MEMBER guest_ctype_scan_not_##suffix(const ByteFacet<Category>* self,Mask mask,const char* first,const char* last) {return scan_bytes<false>(self,mask,first,last);}
BYTE_CLASSIFICATION(old,OldCategory)
BYTE_CLASSIFICATION(modern,NewCategory)
#undef BYTE_CLASSIFICATION

// 舊版分類虛擬函式緊接刪除解構子，VC11 起另外排在兩個參照計數方法後面。
struct WideFacet { const Method* methods; };
using WideIs = bool (MEMBER *)(const WideFacet*,Mask,Wide);
using WideRange = const Wide* (MEMBER *)(const WideFacet*,const Wide*,const Wide*,Mask*);
using WideScan = const Wide* (MEMBER *)(const WideFacet*,Mask,const Wide*,const Wide*);
template<bool Match,unsigned IsSlot>
static const Wide* scan_wide(const WideFacet* self,Mask mask,const Wide* first,const Wide* last) {
    while (first<last && reinterpret_cast<WideIs>(self->methods[IsSlot])(self,mask,*first)!=Match) ++first;
    return first;
}
#define WIDE_CLASSIFICATION(suffix, first_slot) \
    EXPORT bool MEMBER guest_ctype_wide_is_##suffix(const WideFacet* self,Mask mask,Wide c) {return reinterpret_cast<WideIs>(self->methods[first_slot+1])(self,mask,c);} \
    EXPORT const Wide* MEMBER guest_ctype_wide_range_##suffix(const WideFacet* self,const Wide* first,const Wide* last,Mask* out) {return reinterpret_cast<WideRange>(self->methods[first_slot])(self,first,last,out);} \
    EXPORT const Wide* MEMBER guest_ctype_wide_scan_is_##suffix(const WideFacet* self,Mask mask,const Wide* first,const Wide* last) {return reinterpret_cast<WideScan>(self->methods[first_slot+2])(self,mask,first,last);} \
    EXPORT const Wide* MEMBER guest_ctype_wide_scan_not_##suffix(const WideFacet* self,Mask mask,const Wide* first,const Wide* last) {return reinterpret_cast<WideScan>(self->methods[first_slot+3])(self,mask,first,last);} \
    EXPORT const Wide* MEMBER guest_ctype_do_scan_is_##suffix(const WideFacet* self,Mask mask,const Wide* first,const Wide* last) {return scan_wide<true,first_slot+1>(self,mask,first,last);} \
    EXPORT const Wide* MEMBER guest_ctype_do_scan_not_##suffix(const WideFacet* self,Mask mask,const Wide* first,const Wide* last) {return scan_wide<false,first_slot+1>(self,mask,first,last);}
WIDE_CLASSIFICATION(old,1)
WIDE_CLASSIFICATION(modern,3)
#undef WIDE_CLASSIFICATION

extern "C" __declspec(dllimport) int __stdcall GetStringTypeW(unsigned,const Wide*,int,Mask*);
// 這份 CT_CTYPE1 快取由宿主 NLS 填入，與 CRT 的字元遮罩表各有其 ABI。
static Mask guest_getwctype(Wide c,const void*){
    if(c<256)return guest_ctype_classic_masks.latin1[c];
    Mask value=0;
    GetStringTypeW(1,&c,1,&value);
    return value;
}
static const Wide* guest_getwctypes(const Wide* first,const Wide* last,Mask* out,const void*){
    using Address=__UINTPTR_TYPE__;
    const auto start=reinterpret_cast<Address>(first);
    const auto end=reinterpret_cast<Address>(last);
    const int count=static_cast<int>((static_cast<__INTPTR_TYPE__>(end-start))/2);
    // 常見的短區間先讀後寫，保留來源與目的區間部分重疊的結果。
    Mask values[16];
    if(first && out && first!=out && count>=0 && count<=16){
        int i=0;
        while(i<count && first[i]<256){values[i]=guest_ctype_classic_masks.latin1[first[i]];++i;}
        if(i==count){
            for(i=0;i<count;++i)out[i]=values[i];
            return last;
        }
    }
    GetStringTypeW(1,first,count,out);
    return last;
}
EXPORT bool MEMBER guest_ctype_do_is(const WideFacet*,Mask mask,Wide c) {
    Mask value=0;
    GetStringTypeW(1,&c,1,&value);
    return (value & mask)!=0;
}
EXPORT const Wide* MEMBER guest_ctype_do_range(const WideFacet*,const Wide* first,const Wide* last,Mask* out) {
    // NLS 不接受相同的輸入與輸出地址；分段緩衝也避免大型字串配置。
    Mask values[128];
    while (first<last) {
        const auto remaining=last-first;
        if (remaining<=0) return first;
        unsigned n=remaining>128 ? 128U : static_cast<unsigned>(remaining);
        if (!GetStringTypeW(1,first,n,values)) return first;
        for (unsigned i=0;i<n;++i) out[i]=values[i];
        first+=n;
        out+=n;
    }
    return last;
}

// 編譯時以不同本地名稱引用 VC9 與 VC14 的 CRT helper，PE 匯入保留各 DLL 的正式名稱。
#define CASE_IMPORTS(suffix,Category) \
    extern "C" __declspec(dllimport) int __cdecl guest_##suffix##_Tolower(int,const Category*); \
    extern "C" __declspec(dllimport) int __cdecl guest_##suffix##_Toupper(int,const Category*); \
    extern "C" __declspec(dllimport) Wide __cdecl guest_##suffix##_Towlower(Wide,const Category*); \
    extern "C" __declspec(dllimport) Wide __cdecl guest_##suffix##_Towupper(Wide,const Category*);
CASE_IMPORTS(old,OldCategory)
CASE_IMPORTS(modern,NewCategory)
#undef CASE_IMPORTS

static bool classic(const OldCategory& category) { return category.lcid==0; }
static bool classic(const NewCategory& category) { return category.name==nullptr; }
template<bool Upper> static unsigned ascii_case(unsigned c) {
    if constexpr (Upper) return c>='a' && c<='z' ? c-('a'-'A') : c;
    return c>='A' && c<='Z' ? c+('a'-'A') : c;
}
#define CASE_SLOW_PATHS(suffix,Category) \
    template<bool Upper> static char locale_case(char c,const Category& category) { \
        const unsigned byte=static_cast<unsigned char>(c); \
        return static_cast<char>(Upper ? guest_##suffix##_Toupper(byte,&category) : guest_##suffix##_Tolower(byte,&category)); \
    } \
    template<bool Upper> static Wide locale_case(Wide c,const Category& category) { \
        return Upper ? guest_##suffix##_Towupper(c,&category) : guest_##suffix##_Towlower(c,&category); \
    }
CASE_SLOW_PATHS(old,OldCategory)
CASE_SLOW_PATHS(modern,NewCategory)
#undef CASE_SLOW_PATHS

// 即使是 C 語系，大於 255 的寬字元仍依 Windows 的 Unicode 映射規則轉換。
template<bool Upper,class Char,class Category>
static Char map_case(Char c,const Category& category) {
    const unsigned value=sizeof(Char)==1 ? static_cast<unsigned char>(c) : static_cast<unsigned>(c);
    if (classic(category)) {
        if (value<256 || value==0xffff) return static_cast<Char>(ascii_case<Upper>(value));
    } else if (value<128) {
        // 其他 ASCII 字母在 Windows 語系中一致；I／i 須交由土耳其語等特例的語系映射。
        const unsigned mapped=ascii_case<Upper>(value);
        if (value==mapped) return c;
        if constexpr (sizeof(Char)==1) {
            if (category.table && !(category.table[value] & (Upper ? 2U : 1U))) return c;
        }
        if (value!=(Upper ? 'i' : 'I')) return static_cast<Char>(mapped);
    }
    return locale_case<Upper>(c,category);
}
// 公開 C 入口也接受打包的 DBCS 整數；具名語系共用原 CRT 與碼頁服務。
#define PUBLIC_CASE(suffix,Category,op,wideop,upper) \
    static int guest_public_##op##_##suffix(int c,const Category* category){ \
        if(category && classic(*category))return static_cast<int>(ascii_case<upper>(static_cast<unsigned>(c))); \
        return guest_##suffix##_##op(c,category); \
    } \
    static Wide guest_public_##wideop##_##suffix(Wide c,const Category* category){ \
        if(c==0xffff || (category && classic(*category) && c<256))return static_cast<Wide>(ascii_case<upper>(c)); \
        return guest_##suffix##_##wideop(c,category); \
    }
PUBLIC_CASE(old,OldCategory,Tolower,Towlower,false)
PUBLIC_CASE(old,OldCategory,Toupper,Towupper,true)
PUBLIC_CASE(modern,NewCategory,Tolower,Towlower,false)
PUBLIC_CASE(modern,NewCategory,Toupper,Towupper,true)
#undef PUBLIC_CASE
#define PUBLIC_ROW(suffix) {reinterpret_cast<Method>(guest_getwctype),reinterpret_cast<Method>(guest_getwctypes), \
    reinterpret_cast<Method>(guest_public_Tolower_##suffix),reinterpret_cast<Method>(guest_public_Toupper_##suffix), \
    reinterpret_cast<Method>(guest_public_Towlower_##suffix),reinterpret_cast<Method>(guest_public_Towupper_##suffix)}
EXPORT __attribute__((section(".rdata"))) const CtypeTables guest_ctype_classic_masks{{},{},{PUBLIC_ROW(old),PUBLIC_ROW(modern)}};
#undef PUBLIC_ROW
template<bool Upper,class Char,class Category>
static const Char* map_case_range(const Category& category, Char* first, const Char* last) {
    while (first<last) {
        *first=map_case<Upper>(*first,category);
        ++first;
    }
    return last;
}
template<class Char,unsigned Slot>
static Char virtual_case(const WideFacet* self,Char value) {
    using Convert=Char (MEMBER *)(const WideFacet*,Char);
    return reinterpret_cast<Convert>(self->methods[Slot])(self,value);
}
template<class Char,unsigned Slot>
static const Char* virtual_case_range(const WideFacet* self,Char* first,const Char* last) {
    using Convert=const Char* (MEMBER *)(const WideFacet*,Char*,const Char*);
    return reinterpret_cast<Convert>(self->methods[Slot])(self,first,last);
}
#define CASE_METHODS(tag,Char,suffix,Category,op,Upper,slot) \
    EXPORT Char MEMBER guest_ctype_##tag##_##op##_##suffix(const WideFacet* self,Char c) { \
        return virtual_case<Char,slot+1>(self,c); \
    } \
    EXPORT const Char* MEMBER guest_ctype_##tag##_##op##_range_##suffix(const WideFacet* self,Char* first,const Char* last) { \
        return virtual_case_range<Char,slot>(self,first,last); \
    } \
    EXPORT Char MEMBER guest_ctype_##tag##_do_##op##_##suffix(const ByteFacet<Category>* self,Char c) { \
        return map_case<Upper>(c,self->category); \
    } \
    EXPORT const Char* MEMBER guest_ctype_##tag##_do_##op##_range_##suffix(const ByteFacet<Category>* self,Char* first,const Char* last) { \
        return map_case_range<Upper>(self->category,first,last); \
    }
#define CASE_PAIR(tag,Char,suffix,Category,slot) \
    CASE_METHODS(tag,Char,suffix,Category,lower,false,slot) \
    CASE_METHODS(tag,Char,suffix,Category,upper,true,slot+2)
CASE_PAIR(byte,char,old,OldCategory,1)
CASE_PAIR(byte,char,modern,NewCategory,3)
CASE_PAIR(wide,Wide,old,OldCategory,5)
CASE_PAIR(wide,Wide,modern,NewCategory,7)
#undef CASE_PAIR
#undef CASE_METHODS

// _Cvtvec 緊接於整個 _Ctypevec 之後；客體可自行建構 facet，轉碼須讀其轉換向量。
struct OldConversion { unsigned lcid,page; };
struct NewConversion { unsigned page,max_bytes,is_classic; unsigned char lead[32]; };
template<class Category,class Vector>
struct ConversionFacet { ByteFacet<Category> base; Vector conversion; };
using OldFacet=ConversionFacet<OldCategory,OldConversion>;
using NewFacet=ConversionFacet<NewCategory,NewConversion>;
static_assert(__builtin_offsetof(OldFacet,conversion)==(sizeof(void*)==4 ? 24 : 40));
static_assert(__builtin_offsetof(NewFacet,conversion)==6*sizeof(void*));
using Count=__SIZE_TYPE__;
struct ConversionState { unsigned words[2]; };

extern "C" __declspec(dllimport) void __cdecl guest_ctype_range_error();
extern "C" __declspec(dllimport) int __cdecl memcpy_s(void*,Count,const void*,Count);
static unsigned page(const OldConversion& cvt) {return cvt.lcid ? cvt.page : 0;}
static unsigned page(const NewConversion& cvt) {return cvt.is_classic ? 0 : cvt.page;}
static bool direct(unsigned c,unsigned cp) {
    if (!cp) return c<=255;
    // ASCII 相容的常用 Windows 碼頁；其他碼頁由 CRT 判定。
    return c<128 && (cp==65001 || (cp>=1250 && cp<=1258) || cp==932 || cp==936 || cp==949 || cp==950);
}
#define CVT_HELPERS(suffix,Vector) \
    extern "C" __declspec(dllimport) int __cdecl guest_##suffix##_Mbrtowc(Wide*,const char*,Count,ConversionState*,const Vector*); \
    extern "C" __declspec(dllimport) int __cdecl guest_##suffix##_Wcrtomb(char*,Wide,ConversionState*,const Vector*); \
    static int decode(Wide* out,const char* in,ConversionState& state,const Vector& cvt) { \
        return guest_##suffix##_Mbrtowc(out,in,1,&state,&cvt); \
    } \
    static int encode(char* out,Wide c,ConversionState& state,const Vector& cvt) { \
        return guest_##suffix##_Wcrtomb(out,c,&state,&cvt); \
    }
CVT_HELPERS(old,OldConversion)
CVT_HELPERS(modern,NewConversion)
#undef CVT_HELPERS
template<class Facet> static Wide widen(const Facet* self,char c) {
    const unsigned byte=static_cast<unsigned char>(c);
    if (direct(byte,page(self->conversion))) return static_cast<Wide>(byte);
    Wide value{};
    ConversionState state{};
    return decode(&value,&c,state,self->conversion)<0 ? static_cast<Wide>(0xffff) : value;
}
template<class Facet> static char narrow(const Facet* self,Wide c,char fallback) {
    if (direct(c,page(self->conversion))) return static_cast<char>(c);
    char bytes[8];
    ConversionState state{};
    return encode(bytes,c,state,self->conversion)==1 ? bytes[0] : fallback;
}
static char widen(const WideFacet*,char c) {return c;}
static char narrow(const WideFacet*,char c,char) {return c;}

template<class Char,class Facet>
static const char* widen_range(const Facet* self,const char* first,const char* last,Char* dest) {
    while (first!=last) *dest++=widen(self,*first++);
    return last;
}
template<class Char,class Facet>
static const Char* narrow_range(const Facet* self,const Char* first,const Char* last,char fallback,char* dest) {
    while (first!=last) *dest++=narrow(self,*first++,fallback);
    return last;
}
#define CVT_BASE(tag,Char,Facet,suffix) \
    EXPORT Char MEMBER guest_ctype_##tag##_do_widen_##suffix(const Facet* self,char c) {return widen(self,c);} \
    EXPORT char MEMBER guest_ctype_##tag##_do_narrow_##suffix(const Facet* self,Char c,char fallback) {return narrow(self,c,fallback);} \
    EXPORT const char* MEMBER guest_ctype_##tag##_do_widen_range_##suffix(const Facet* self,const char* first,const char* last,Char* dest) {return widen_range(self,first,last,dest);} \
    EXPORT const Char* MEMBER guest_ctype_##tag##_do_narrow_range_##suffix(const Facet* self,const Char* first,const Char* last,char fallback,char* dest) {return narrow_range(self,first,last,fallback,dest);}
CVT_BASE(byte,char,WideFacet,plain)
CVT_BASE(wide,Wide,OldFacet,old)
CVT_BASE(wide,Wide,NewFacet,modern)
#undef CVT_BASE

template<unsigned Slot,class Result,class... Args>
static Result virtual_convert(const WideFacet* self,Args... args) {
    using Convert=Result (MEMBER *)(const WideFacet*,Args...);
    return reinterpret_cast<Convert>(self->methods[Slot])(self,args...);
}
#define CVT_PUBLIC_WIDEN(tag,Char,suffix,wslot) \
    EXPORT Char MEMBER guest_ctype_##tag##_widen_##suffix(const WideFacet* self,char c) {return virtual_convert<wslot+1,Char>(self,c);} \
    EXPORT const char* MEMBER guest_ctype_##tag##_widen_range_##suffix(const WideFacet* self,const char* first,const char* last,Char* dest) {return virtual_convert<wslot,const char*>(self,first,last,dest);}
#define CVT_PUBLIC_NARROW(tag,Char,suffix,nslot) \
    EXPORT char MEMBER guest_ctype_##tag##_narrow_##suffix(const WideFacet* self,Char c,char fallback) {return virtual_convert<nslot+1,char>(self,c,fallback);} \
    EXPORT const Char* MEMBER guest_ctype_##tag##_narrow_range_##suffix(const WideFacet* self,const Char* first,const Char* last,char fallback,char* dest) {return virtual_convert<nslot,const Char*>(self,first,last,fallback,dest);}
CVT_PUBLIC_WIDEN(byte,char,old,5)
CVT_PUBLIC_WIDEN(byte,char,modern,7)
CVT_PUBLIC_WIDEN(wide,Wide,old,9)
CVT_PUBLIC_WIDEN(wide,Wide,modern,11)
CVT_PUBLIC_NARROW(byte,char,old,7)
CVT_PUBLIC_NARROW(byte,char,vc89,8)
CVT_PUBLIC_NARROW(byte,char,modern,9)
CVT_PUBLIC_NARROW(wide,Wide,old,11)
CVT_PUBLIC_NARROW(wide,Wide,vc89,12)
CVT_PUBLIC_NARROW(wide,Wide,modern,13)
#undef CVT_PUBLIC_NARROW
#undef CVT_PUBLIC_WIDEN

// VC8／VC9 的有界區間各有獨立虛擬槽。窄字元版採 CRT 的 memcpy_s 錯誤契約，
// 寬字元版以元素數檢查容量，目的範圍過小時，在寫入前拋出 out_of_range。
#define CVT_CHECKED(tag,Char,wslot,nslot) \
    EXPORT const char* MEMBER guest_ctype_##tag##_widen_s(const WideFacet* self,const char* first,const char* last,Char* dest,Count size) {return virtual_convert<wslot,const char*>(self,first,last,dest,size);} \
    EXPORT const Char* MEMBER guest_ctype_##tag##_narrow_s(const WideFacet* self,const Char* first,const Char* last,char fallback,char* dest,Count size) {return virtual_convert<nslot,const Char*>(self,first,last,fallback,dest,size);}
CVT_CHECKED(byte,char,7,10)
CVT_CHECKED(wide,Wide,11,14)
#undef CVT_CHECKED
EXPORT const char* MEMBER guest_ctype_byte_do_widen_s(const WideFacet*,const char* first,const char* last,char* dest,Count size) {
    memcpy_s(dest,size,first,static_cast<Count>(last-first));
    return last;
}
EXPORT const char* MEMBER guest_ctype_byte_do_narrow_s(const WideFacet* self,const char* first,const char* last,char,char* dest,Count size) {
    return guest_ctype_byte_do_widen_s(self,first,last,dest,size);
}
EXPORT const char* MEMBER guest_ctype_wide_do_widen_s(const OldFacet* self,const char* first,const char* last,Wide* dest,Count size) {
    if (static_cast<Count>(last-first)>size) {guest_ctype_range_error();__builtin_unreachable();}
    return widen_range(self,first,last,dest);
}
EXPORT const Wide* MEMBER guest_ctype_wide_do_narrow_s(const OldFacet* self,const Wide* first,const Wide* last,char fallback,char* dest,Count size) {
    if (static_cast<Count>(last-first)>size) {guest_ctype_range_error();__builtin_unreachable();}
    return narrow_range(self,first,last,fallback,dest);
}
