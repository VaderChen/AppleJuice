// 各版 _Getint 都以參照推進兩端的實際迭代器。VC8 的容器指標在游標之前。
namespace {
extern "C" __declspec(dllimport) int* __cdecl time_errno();
#define EARLY_INPUT(profile) \
    extern "C" __declspec(dllimport) int MEMBER time_##profile##_sgetc_d(void*); \
    extern "C" __declspec(dllimport) int MEMBER time_##profile##_sbumpc_d(void*); \
    extern "C" __declspec(dllimport) Wide MEMBER time_##profile##_sgetc_w(void*); \
    extern "C" __declspec(dllimport) Wide MEMBER time_##profile##_sbumpc_w(void*);
EARLY_INPUT(vc6)
EARLY_INPUT(vc9)
#undef EARLY_INPUT

template<class Unit> static auto integer_stream(unsigned version){
    if constexpr(sizeof(Unit)==1){
        struct Calls {decltype(&time_sgetc_d) peek,take;};
        if(version==60)return Calls{time_vc6_sgetc_d,time_vc6_sbumpc_d};
        if(version<100)return Calls{time_vc9_sgetc_d,time_vc9_sbumpc_d};
        if(version==100)return Calls{time_old_sgetc_d,time_old_sbumpc_d};
        return Calls{time_sgetc_d,time_sbumpc_d};
    }else{
        struct Calls {decltype(&time_sgetc_w) peek,take;};
        if(version==60)return Calls{time_vc6_sgetc_w,time_vc6_sbumpc_w};
        if(version<100)return Calls{time_vc9_sgetc_w,time_vc9_sbumpc_w};
        if(version==100)return Calls{time_old_sgetc_w,time_old_sbumpc_w};
        return Calls{time_sgetc_w,time_sbumpc_w};
    }
}

template<class Unit> struct IntegerAlphabet {
    const LegacyTimeGetFacet* time;
    FacetObject* type;
    unsigned version;
    Unit widen(char c) const {
        if constexpr(sizeof(Unit)==1)return static_cast<unsigned char>(c);
        if(version<=70)return time_current_btowc(static_cast<unsigned char>(c));
        return time_legacy_wide(time->conversion,c);
    }
    char narrow(Unit c) const {
        if(version>=110)return narrow_format(type,c);
        if constexpr(sizeof(Unit)==1)return static_cast<char>(c);
        return static_cast<char>(time_current_wctob(c));
    }
    bool classify(Unit c,short mask) const {
        if constexpr(sizeof(Unit)==1)return time_space_d(type,mask,static_cast<char>(c));
        using Classify=bool (MEMBER *)(FacetObject*,short,Wide);
        return reinterpret_cast<Classify>((*type)[4])(type,mask,c);
    }
};

template<class Unit> static TimeInput<Unit>& integer_cursor(void* iterator,unsigned version){
    return *reinterpret_cast<TimeInput<Unit>*>(static_cast<unsigned char*>(iterator)+(version==80?sizeof(void*):0));
}
template<class Unit>
__attribute__((noinline)) static int time_integer(const LegacyTimeGetFacet* self,void* begin,void* end,
        int low,int high,int* value,FacetObject* type,unsigned version,unsigned* consumed=nullptr){
    auto& first=integer_cursor<Unit>(begin,version);
    auto& last=integer_cursor<Unit>(end,version);
    const auto stream=integer_stream<Unit>(version);
    const IntegerAlphabet<Unit> chars{self,type,version};
    const auto more=[&]{first.refresh_with(stream.peek);last.refresh_with(stream.peek);return bool(first.buffer)!=bool(last.buffer);};
    const auto take=[&]{first.advance_with(stream.take);};
    const bool modern=version>=110,facet_conversion=version>=71 && !modern;
    const Unit zero=facet_conversion?chars.widen('0'):static_cast<Unit>('0');
    const bool bounded=version==140;
    const unsigned limit=high<=9?1U:high<=99?2U:high<=999?3U:4U;
    unsigned used=0;
    const auto accept=[&]{take();used=bounded?used+1:1;};
    const auto room=[&]{return !bounded || used<limit;};
    if(bounded)while(more() && room() && chars.classify(first.value,8))accept();
    bool negative=false;
    if(more() && room()){
        if(modern){
            const auto sign=chars.narrow(first.value);
            if(sign=='-' || sign=='+'){negative=sign=='-';take();}
        }else if(first.value==chars.widen('+'))take();
        else if(first.value==chars.widen('-')){negative=true;take();}
    }
    while(more() && room()){
        if(modern?chars.narrow(first.value)!='0':first.value!=(facet_conversion?zero:chars.widen('0')))break;
        accept();
    }
    const unsigned largest=negative?0x80000000U:0x7fffffffU;
    unsigned magnitude=0;
    bool overflow=false;
    while(more()){
        const unsigned digit=facet_conversion?static_cast<unsigned>(first.value)-zero:
            static_cast<unsigned>(static_cast<unsigned char>(chars.narrow(first.value)))-'0';
        if(digit>9 || !room())break;
        if(magnitude>(largest-digit)/10)overflow=true;
        else magnitude=magnitude*10+digit;
        accept();
    }
    // VC6 至 VC7.1 的 strtol 會先清 errno，較新版本只在溢位時寫入 ERANGE。
    if(overflow || version<=71)*time_errno()=overflow?34:0;
    const int number=static_cast<int>(negative?0U-magnitude:magnitude);
    const int state=more()?0:1;
    if(consumed)*consumed=used;
    if(!used || overflow || number<low || number>high)return state|2;
    *value=number;
    return state;
}
}

#define TI_STATIC(ver,tag,Unit) \
    EXPORT int __cdecl ti##ver##tag(void* first,void* last,int low,int high,int* value){ \
        return time_integer<Unit>(nullptr,first,last,low,high,value,nullptr,ver); \
    }
#define TI_MEMBER(ver,tag,Unit) \
    EXPORT int __cdecl ti##ver##tag(const LegacyTimeGetFacet* self,void* first,void* last,int low,int high,int* value){ \
        return time_integer<Unit>(self,first,last,low,high,value,nullptr,ver); \
    }
#define TI_CTYPE(ver,tag,Unit) \
    EXPORT int __cdecl ti##ver##tag(const void*,void* first,void* last,int low,int high,int* value,FacetObject* type){ \
        return time_integer<Unit>(nullptr,first,last,low,high,value,type,ver); \
    }
#define TI_SET(ver,fn) fn(ver,d,unsigned char) fn(ver,w,Wide)
TI_SET(60,TI_STATIC)
#ifdef __i386__
TI_SET(70,TI_STATIC)
TI_SET(71,TI_MEMBER)
#endif
TI_SET(80,TI_MEMBER)
TI_SET(90,TI_MEMBER)
TI_SET(100,TI_MEMBER)
TI_SET(110,TI_CTYPE)
TI_SET(140,TI_CTYPE)
#undef TI_SET
#undef TI_CTYPE
#undef TI_MEMBER
#undef TI_STATIC
