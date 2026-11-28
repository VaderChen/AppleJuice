// VC10 起，輸入迭代器保存 streambuf、前瞻旗標與快取字元。兩端都可觸發 underflow。
namespace {
extern "C" __declspec(dllimport) int MEMBER time_sgetc_d(void*);
extern "C" __declspec(dllimport) int MEMBER time_sbumpc_d(void*);
extern "C" __declspec(dllimport) Wide MEMBER time_sgetc_w(void*);
extern "C" __declspec(dllimport) Wide MEMBER time_sbumpc_w(void*);
extern "C" __declspec(dllimport) bool MEMBER time_space_d(FacetObject*,short,char);

extern "C" __declspec(dllimport) int MEMBER time_old_sgetc_d(void*);
extern "C" __declspec(dllimport) int MEMBER time_old_sbumpc_d(void*);
extern "C" __declspec(dllimport) Wide MEMBER time_old_sgetc_w(void*);
extern "C" __declspec(dllimport) Wide MEMBER time_old_sbumpc_w(void*);
extern "C" __declspec(dllimport) bool MEMBER time_old_space_d(FacetObject*,short,char);

struct LegacyTimeGetFacet {
    void** methods;
    __SIZE_TYPE__ references;
    const void* days;
    const void* months;
    int order;
    TimeConversion conversion;
};
static_assert(__builtin_offsetof(LegacyTimeGetFacet,conversion)==4*sizeof(void*)+4);

template<class Unit,bool Legacy=false> struct TimeInput {
    void* buffer;
    bool cached;
    Unit value;

    template<class Read> void refresh_with(Read read) {
        if (cached) return;
        if (buffer) {
            const auto next=read(buffer);
            if (next==static_cast<decltype(next)>(-1)) buffer=nullptr;
            else value=static_cast<Unit>(next);
        }
        cached=true;
    }
    void refresh() {
        if constexpr(sizeof(Unit)==1)refresh_with(Legacy?time_old_sgetc_d:time_sgetc_d);
        else refresh_with(Legacy?time_old_sgetc_w:time_sgetc_w);
    }
    Unit peek() { refresh(); return value; }
    template<class Take> void advance_with(Take take) {
        if(buffer && take(buffer)==static_cast<decltype(take(buffer))>(-1))buffer=nullptr;
        cached=!buffer;
    }
    void advance() {
        if constexpr(sizeof(Unit)==1)advance_with(Legacy?time_old_sbumpc_d:time_sbumpc_d);
        else advance_with(Legacy?time_old_sbumpc_w:time_sbumpc_w);
    }
    bool equal(TimeInput& last) {
        refresh();
        last.refresh();
        return bool(buffer)==bool(last.buffer);
    }
};
static_assert(sizeof(TimeInput<Wide>)==2*sizeof(void*) && sizeof(TimeInput<char>)==2*sizeof(void*));
static_assert(__builtin_offsetof(TimeInput<char>,value)==sizeof(void*)+1);
static_assert(__builtin_offsetof(TimeInput<Wide>,value)==sizeof(void*)+2);

template<class Unit,bool Legacy=false> struct TimeReader {
    void*** self;
    TimeInput<Unit,Legacy> current,last;
    void* ios;
    int* state;
    void* date;
    FacetObject* type;
    unsigned version;
    bool at_end() { return current.equal(last); }
    bool space(Unit unit) const {
        if constexpr (sizeof(Unit)==1) return (Legacy?time_old_space_d:time_space_d)(type,8,static_cast<char>(unit));
        using Classify=bool (MEMBER *)(FacetObject*,short,Wide);
        return reinterpret_cast<Classify>((*type)[Legacy?2:4])(type,8,unit);
    }
    Unit lower(Unit unit) const {
        using Lower=Unit (MEMBER *)(FacetObject*,Unit);
        return reinterpret_cast<Lower>((*type)[sizeof(Unit)==1?4:8])(type,unit);
    }
    void whitespace() {
        while (!at_end() && space(current.value)) current.advance();
    }
    void field(char spec,char modifier=0) {
        alignas(16) TimeInput<Unit,Legacy> after;
#ifdef __i386__
        facet_get<Legacy?7:9>(self,&after,current,last,ios,state,date,spec,modifier);
#else
        facet_get<Legacy?7:9>(self,&after,&current,&last,ios,state,date,spec,modifier);
#endif
        current=after;
    }
    Unit widen_byte(char byte) const {
        if constexpr (Legacy && sizeof(Unit)>1)
            return time_legacy_wide(reinterpret_cast<const LegacyTimeGetFacet*>(self)->conversion,byte);
        else return static_cast<unsigned char>(byte);
    }
    char specifier(Unit unit) const {
        if constexpr (!Legacy) return narrow_format(type,unit);
        else if constexpr (sizeof(Unit)==1) return static_cast<char>(unit);
        else return time_legacy_byte(reinterpret_cast<const LegacyTimeGetFacet*>(self)->conversion,unit);
    }
    // 舊版將尾端的百分號與修飾字元視為字面值，VC14 遇到不完整格式即設 failbit。
    void tail(Unit percent,char modifier) {
        if (version==140 || current.peek()!=percent) { *state|=2; return; }
        current.advance();
        if (!modifier) return;
        if (at_end() || (Legacy?current.value!=static_cast<Unit>(modifier):specifier(current.value)!=modifier)) *state|=2;
        else current.advance();
    }
    void range(const Unit* fmt,const Unit* stop) {
        const Unit percent_unit=widen_byte('%');
        if (version==140) *state=0;
        while (fmt!=stop) {
            if (version==140) {
                if (*state) break;
                if (at_end()) { *state=3; break; }
            }
            if (Legacy?*fmt!=percent_unit:specifier(*fmt)!='%') {
                if (space(*fmt)) whitespace();
                else {
                    Unit unit=current.peek();
                    if (version==140 ? lower(unit)!=lower(*fmt) : unit!=*fmt) { *state|=2; break; }
                    current.advance();
                }
            } else {
                const Unit percent=*fmt++;
                if (fmt==stop) { tail(percent,0); break; }
                char spec=specifier(*fmt),modifier=0;
                if (spec=='E' || spec=='O' || spec=='Q' || spec=='#') {
                    modifier=spec;
                    if (++fmt==stop) { tail(percent,modifier); break; }
                    spec=specifier(*fmt);
                }
                field(spec,modifier);
            }
            ++fmt;
        }
        if (version!=140 && at_end()) *state|=1;
    }
    void format(const char* fmt) {
        while (*fmt) {
            if (version==140 && at_end()) { *state|=2; break; }
            if (*fmt=='%') {
                const char spec=*++fmt;
                field(spec);
                if (!spec) break;
            } else if (*fmt==' ') whitespace();
            else {
                const auto unit=current.peek();
                if (Legacy?unit!=widen_byte(*fmt):specifier(unit)!=*fmt) { *state|=2; break; }
                current.advance();
            }
            ++fmt;
        }
        if (at_end()) *state|=1;
    }
};
}

#define TIME_INPUT(ver,tag,Unit,kind) \
    EXPORT TimeInput<Unit,(ver==100)>* MEMBER tir##ver##tag(void*** self,TimeInput<Unit,(ver==100)>* out,TimeInput<Unit,(ver==100)> first,TimeInput<Unit,(ver==100)> last, \
            void* ios,int* state,void* date,const Unit* fmt,const Unit* end){ \
        TimeReader<Unit,(ver==100)> reader{self,first,last,ios,state,date,stream_ctype(ver,kind,ios),ver}; \
        reader.range(fmt,end);*out=reader.current;return out; \
    } \
    EXPORT TimeInput<Unit,(ver==100)>* MEMBER tif##ver##tag(void*** self,TimeInput<Unit,(ver==100)>* out,TimeInput<Unit,(ver==100)> first,TimeInput<Unit,(ver==100)> last, \
            void* ios,int* state,void* date,const char* fmt){ \
        TimeReader<Unit,(ver==100)> reader{self,first,last,ios,state,date,stream_ctype(ver,kind,ios),ver}; \
        reader.format(fmt);*out=reader.current;return out; \
    }
#define TIME_INPUTS(ver) TIME_INPUT(ver,d,unsigned char,0) TIME_INPUT(ver,g,Wide,1) TIME_INPUT(ver,w,Wide,2)
TIME_INPUTS(100)
TIME_INPUTS(110)
TIME_INPUTS(120)
TIME_INPUTS(140)
#undef TIME_INPUTS
#undef TIME_INPUT
