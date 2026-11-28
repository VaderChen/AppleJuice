// VC6／VC7 依目前 CRT 轉窄，VC7.1～VC10 依 time_put 物件自身的 _Cvtvec。
namespace {
struct TimeConversion {unsigned lcid, codepage;};
struct TimeFacet {void** methods; __UINTPTR_TYPE__ references; void* names; TimeConversion conversion;};
static_assert(__builtin_offsetof(TimeFacet,conversion)==3*sizeof(void*));
extern "C" __declspec(dllimport) int __cdecl time_current_wctob(unsigned);
extern "C" __declspec(dllimport) Wide __cdecl time_current_btowc(int);
extern "C" __declspec(dllimport) int __cdecl guest_old_Mbrtowc(Wide*,const char*,__SIZE_TYPE__,void*,const TimeConversion*);
extern "C" __declspec(dllimport) int __cdecl guest_old_Wcrtomb(char*,Wide,void*,const TimeConversion*);

static char time_legacy_byte(const TimeConversion& conversion,Wide unit){
    if(!conversion.lcid && unit<=255)return static_cast<char>(unit);
    char bytes[8]{};
    unsigned state[2]{};
    guest_old_Wcrtomb(bytes,unit,state,&conversion);
    return bytes[0];
}
static Wide time_legacy_wide(const TimeConversion& conversion,char byte){
    if(!conversion.lcid)return static_cast<unsigned char>(byte);
    Wide unit{};
    unsigned state[2]{};
    guest_old_Mbrtowc(&unit,&byte,1,state,&conversion);
    return unit;
}
template<unsigned Version,class Unit>
char time_format_byte(const TimeFacet* self,Unit unit){
    if constexpr(sizeof(Unit)==1)return static_cast<char>(unit);
    else if constexpr(Version<=70)return static_cast<char>(time_current_wctob(unit));
    else return time_legacy_byte(self->conversion,unit);
}
template<unsigned Version,class Unit>
static Unit percent_sign(const TimeFacet* self){
    if constexpr(sizeof(Unit)==1)return '%';
    else if constexpr(Version<=70)return time_current_btowc('%');
    else return time_legacy_wide(self->conversion,'%');
}

template<unsigned Version,class It,class Unit,class Write>
static It* time_put_range(TimeFacet* self,It* result,It dest,void* ios,Unit fill,const void* date,
                          const Unit* first,const Unit* last,Write write){
    const auto percent=percent_sign<Version,Unit>(self);
    while(first!=last){
        const auto literal=*first++;
        if(literal!=percent || first==last){
            emit_numeric_unit(dest,literal,write);
            continue;
        }
        char spec=time_format_byte<Version>(self,*first++);
        char modifier=0;
        if(spec=='E' || spec=='O' || spec=='Q' || spec=='#'){
            if(first==last){
                emit_numeric_unit(dest,literal,write);
                emit_numeric_unit(dest,static_cast<Unit>(spec),write);
                break;
            }
            modifier=spec;
            spec=time_format_byte<Version>(self,*first++);
        }
        alignas(16) It next;
#ifdef __i386__
        const auto arg=dest;
#else
        const auto arg=&dest;
#endif
        auto object=reinterpret_cast<void***>(self);
        if constexpr(Version==60)facet_put<1>(object,&next,arg,ios,date,spec,modifier);
        else facet_put<1>(object,&next,arg,ios,fill,date,spec,modifier);
        dest=next;
    }
    *result=dest;
    return result;
}
}

#define TIME_RANGE_60(tag,Unit,write) \
    EXPORT NumDest* MEMBER tr60##tag(TimeFacet* self,NumDest* result,NumDest dest,void* ios,const void* date,const Unit* first,const Unit* last){ \
        return time_put_range<60>(self,result,dest,ios,static_cast<Unit>(0),date,first,last,write); \
    }
#define TIME_RANGE(ver,It,tag,Unit,write) \
    EXPORT It* MEMBER tr##ver##tag(TimeFacet* self,It* result,It dest,void* ios,Unit fill,const void* date,const Unit* first,const Unit* last){ \
        return time_put_range<ver>(self,result,dest,ios,fill,date,first,last,write); \
    }
#define TIME_RANGE_SET(ver,It,buf) \
    TIME_RANGE(ver,It,d,unsigned char,npstream##buf##d) \
    TIME_RANGE(ver,It,w,Wide,npstream##buf##w)
TIME_RANGE_60(d,unsigned char,npstream60d)
TIME_RANGE_60(w,Wide,npstream60w)
#ifdef __i386__
TIME_RANGE_SET(70,NumDest,90)
#endif
TIME_RANGE_SET(80,NumDest80,90)
TIME_RANGE_SET(90,NumDest,90)
TIME_RANGE_SET(100,NumDest,100)
#undef TIME_RANGE_SET
#undef TIME_RANGE
#undef TIME_RANGE_60

// 由載入器填入各 CRT 匯出的 locale::id 位址。表位於唯讀區，id 值仍由客體維護。
EXPORT __attribute__((section(".rdata"))) __UINTPTR_TYPE__ const volatile guest_ctype_id_cells[4][3]{};
namespace {
using FacetObject=void**;
struct CTypeLocaleImp {FacetObject table; __UINTPTR_TYPE__ references; FacetObject** facets; __SIZE_TYPE__ count;};
extern "C" __declspec(dllimport) void* MEMBER time_getloc100(void*,void*);
extern "C" __declspec(dllimport) FacetObject* MEMBER time_decref100(FacetObject*);
extern "C" __declspec(dllimport) void* MEMBER time_getloc110(void*,void*);
extern "C" __declspec(dllimport) void* MEMBER time_getloc120(void*,void*);
extern "C" __declspec(dllimport) void* MEMBER time_getloc140(void*,void*);
extern "C" __declspec(dllimport) void __cdecl _lock_locales();
extern "C" __declspec(dllimport) void __cdecl _unlock_locales();
extern "C" __declspec(dllimport) __UINTPTR_TYPE__ __cdecl LookupCtype(unsigned,unsigned,FacetObject*);
extern "C" __declspec(dllimport) void __cdecl ThrowCtypeError(unsigned);

static void release_stream_locimp(unsigned version,FacetObject* imp){
    using Decref=FacetObject* (MEMBER *)(FacetObject*);
    using Delete=void* (MEMBER *)(FacetObject*,unsigned);
    const auto decref=version==100?time_decref100:reinterpret_cast<Decref>((*imp)[2]);
    if(auto retired=decref(imp))
        reinterpret_cast<Delete>((*retired)[0])(retired,1);
}
// 呼叫端交付暫時 locale 的參考；取得 facet 後先釋放 locale，再呼叫字元方法。
static FacetObject* take_locale_ctype(unsigned version,unsigned kind,FacetObject* imp){
    _lock_locales();
    const auto row=(version-100)/10-(version==140);
    const auto id=*reinterpret_cast<const __SIZE_TYPE__*>(guest_ctype_id_cells[row][kind]);
    const auto layout=reinterpret_cast<const CTypeLocaleImp*>(imp);
    auto installed=id && id<layout->count?layout->facets[id]:nullptr;
    const auto facet=installed?reinterpret_cast<__UINTPTR_TYPE__>(installed):LookupCtype(version,kind,imp);
    _unlock_locales();
    release_stream_locimp(version,imp);
    if(facet<=1)ThrowCtypeError(static_cast<unsigned>(facet));
    return reinterpret_cast<FacetObject*>(facet);
}
static FacetObject* stream_locimp(unsigned version,void* ios){
    FacetObject* locale[2]{};
    const auto getloc=version==100?time_getloc100:version==110?time_getloc110:version==120?time_getloc120:time_getloc140;
    getloc(ios,locale);
    return locale[version==140];
}
static FacetObject* stream_ctype(unsigned version,unsigned kind,void* ios){
    return take_locale_ctype(version,kind,stream_locimp(version,ios));
}

template<class Unit> static char narrow_format(FacetObject* type,Unit unit){
    using Narrow=char (MEMBER *)(FacetObject*,Unit,char);
    return reinterpret_cast<Narrow>((*type)[sizeof(Unit)==1?10:14])(type,unit,0);
}

// VC14 的範圍多載只檢查該格式會用到的 tm 欄位。
enum TimeFieldMask : unsigned {
    Second=1,Minute=2,Hour=4,MonthDay=8,Month=16,Year=32,WeekDay=64,YearDay=128,Unknown=256
};
static unsigned format_fields(char spec){
    switch(spec){
    case 'S':return Second;
    case 'M':return Minute;
    case 'H':case 'I':case 'p':return Hour;
    case 'd':case 'e':return MonthDay;
    case 'b':case 'B':case 'h':case 'm':return Month;
    case 'C':case 'y':case 'Y':return Year;
    case 'a':case 'A':case 'u':case 'w':return WeekDay;
    case 'j':return YearDay;
    case 'U':case 'W':return WeekDay|YearDay;
    case 'R':return Hour|Minute;
    case 'D':case 'F':case 'x':return Year|Month|MonthDay;
    case 'g':case 'G':return Year|WeekDay|YearDay;
    case 'r':case 'X':case 'T':return Hour|Minute|Second;
    case 'c':return WeekDay|Month|MonthDay|Hour|Minute|Second|Year;
    case 'V':case 'z':case 'Z':case 'n':case 't':return 0;
    default:return Unknown;
    }
}
static bool valid_time_fields(const int* date,unsigned fields){
    static constexpr int low[]{0,0,0,1,0,-1900,0,0};
    static constexpr int high[]{60,59,23,31,11,8099,6,365};
    if(!date)return false;
    for(unsigned i=0;fields;++i,fields>>=1)
        if((fields&1) && (date[i]<low[i] || date[i]>high[i]))return false;
    return true;
}

template<class Unit,class Write>
static NumDest* modern_time_put_range(void*** self,NumDest* result,NumDest dest,void* ios,Unit fill,
        const int* date,const Unit* first,const Unit* last,unsigned version,unsigned kind,Write write){
    auto type=stream_ctype(version,kind,ios);
    while(first!=last){
        if(narrow_format(type,*first)!='%'){
            emit_numeric_unit(dest,*first++,write);
            continue;
        }
        if(++first==last){
            emit_numeric_unit(dest,first[-1],write);
            break;
        }
        const Unit raw=*first;
        char spec=narrow_format(type,raw);
        const Unit percent=first[-1];
        const Unit raw_modifier=version==140 && sizeof(Unit)>1?raw:static_cast<Unit>(spec);
        char modifier=0;
        if(spec=='E' || spec=='O' || spec=='Q' || spec=='#'){
            if(++first==last){
                emit_numeric_unit(dest,percent,write);
                emit_numeric_unit(dest,raw_modifier,write);
                break;
            }
            modifier=spec;spec=narrow_format(type,*first);
        }
        if(version==140){
            const unsigned fields=format_fields(spec);
            if(spec=='%' && !modifier){emit_numeric_unit(dest,percent,write);++first;continue;}
            if(fields==Unknown){
                emit_numeric_unit(dest,percent,write);
                if(modifier)emit_numeric_unit(dest,raw_modifier,write);
                emit_numeric_unit(dest,sizeof(Unit)>1?*first:static_cast<Unit>(spec),write);
                ++first;continue;
            }
            if(!valid_time_fields(date,fields)){emit_numeric_unit(dest,static_cast<Unit>('?'),write);++first;continue;}
        }
        alignas(16) NumDest next;
#ifdef __i386__
        facet_put<3>(self,&next,dest,ios,fill,date,spec,modifier);
#else
        facet_put<3>(self,&next,&dest,ios,fill,date,spec,modifier);
#endif
        dest=next;++first;
    }
    *result=dest;return result;
}
}

#define MODERN_TIME_RANGE(ver,tag,Unit,kind,write) \
    EXPORT NumDest* MEMBER tr##ver##tag(void*** self,NumDest* result,NumDest dest,void* ios,Unit fill, \
            const int* date,const Unit* first,const Unit* last){ \
        return modern_time_put_range(self,result,dest,ios,fill,date,first,last,ver,kind,write); \
    }
#define MODERN_TIME_RANGES(ver) \
    MODERN_TIME_RANGE(ver,d,unsigned char,0,npstream140d) \
    MODERN_TIME_RANGE(ver,g,Wide,1,npstream140w) \
    MODERN_TIME_RANGE(ver,w,Wide,2,npstream140w)
MODERN_TIME_RANGES(110)
MODERN_TIME_RANGES(120)
MODERN_TIME_RANGES(140)
#undef MODERN_TIME_RANGES
#undef MODERN_TIME_RANGE
