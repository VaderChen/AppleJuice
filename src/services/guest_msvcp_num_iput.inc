// _Iput 的格式來源為已轉好的窄字元整數。VC10 以前會將分組記號直接插入呼叫者的緩衝區。
#include "guest_msvcp_numeric_output.hpp"
namespace {
struct IntegerOutput : NumericOutput {
    char* text;
    FieldSize size,prefix;
    void* widened;
    FacetObject* ctype;
};
static FieldSize integer_prefix(const IntegerOutput& f){
    const FieldSize sign=f.size && (f.text[0]=='+' || f.text[0]=='-');
    const bool hex=f.version>=110?(f.flags()&0xe00)==0x800:!sign;
    return hex && f.size-sign>=2 && f.text[sign]=='0' && (f.text[sign+1]=='x' || f.text[sign+1]=='X')?sign+2:sign;
}
template<class Unit> __attribute__((noinline)) static int write_integer(IntegerOutput& f,FacetObject* punct,
        const signed char* groups,FieldSize length){
    const bool modern=f.version>=110;
    const auto separator=[&]() -> Unit {
        return punctuation_unit<Unit>(punct,modern?4:2,',');
    };
    if(f.version>=71 && !modern)f.prefix=integer_prefix(f);
    const bool active=length && groups[0]>0 && groups[0]!=127;
    Unit sep{};
    if(f.version<=70 || (modern && active))sep=separator();
    const char marker=f.version<80?',':'\0';
    auto wide=static_cast<Unit*>(f.widened);
    const auto count=modern?insert_groups(wide,f.size,f.size,f.prefix,sep,groups,length,false):
                            insert_groups(f.text,f.size,f.size,f.prefix,marker,groups,length,true);
    FieldSize fill=output_padding(f,count);
    const auto align=f.flags()&0x1c0U;
    auto write=numeric_writer<Unit>(f.version);
    const auto put=[&](Unit unit){emit_numeric_unit(f.dest,unit,write);};
    const auto padding=[&]{while(fill){put(static_cast<Unit>(f.fill));--fill;}};
    if(align!=0x40 && align!=0x100)padding();
    FieldSize at=0;
    if(align==0x100){
        while(at<f.prefix){put(modern?wide[at]:output_byte<Unit>(f,f.text[at]));++at;}
        padding();
    }
    if(!modern && f.version>=71)sep=separator();
    if(modern){while(at<count)put(wide[at++]);}
    else{
        const bool replace=f.version>=71 || count!=f.size;
        while(at<count){
            auto end=at;
            while(end<count && (!replace || f.text[end]!=marker))++end;
            while(at<end)put(output_byte<Unit>(f,f.text[at++]));
            if(at<count){++at;if(sep)put(sep);}
        }
    }
    f.reset_width();padding();return 0;
}

template<class Unit> static int prepare_integer(IntegerOutput& f,Unit* widened){
    if(widened){
        f.widened=widened;
        auto type=f.ctype;
        volatile Unit* initial=widened;
        for(FieldSize i=0;i<=f.size;++i)initial[i]=0;
        using Widen=const char* (MEMBER *)(FacetObject*,const char*,const char*,Unit*);
        reinterpret_cast<Widen>((*type)[sizeof(Unit)==1?7:11])(type,f.text,f.text+f.size,widened);
    }
    if(auto punct=output_punct(f))return WithOutputGrouping(f.version,f.kind,punct,&f,false);
    return write_integer<Unit>(f,nullptr,nullptr,0);
}
template<class Unit> __attribute__((noinline)) static void put_integer(IntegerOutput& f){
    const bool modern=f.version>=110;
    f.prefix=(modern || f.version<=70)?integer_prefix(f):0;
    if(!modern){prepare_integer<Unit>(f,nullptr);return;}
    f.ctype=stream_ctype(f.version,f.kind,f.ios);
    Unit local[128];
    if(f.size<=64){prepare_integer(f,local);return;}
    constexpr FieldSize maximum=~FieldSize(0)/(2*sizeof(Unit));
    WithOutputStorage(&f,f.size>maximum?~FieldSize(0):2*sizeof(Unit)*f.size,false);
}
template<unsigned Version,unsigned Kind,class It,class Unit>
static It* integer_output(const void* self,It* result,It dest,void* ios,Unit fill,char* text,FieldSize count){
    IntegerOutput f;
    f.version=Version;f.kind=Kind;f.fill=fill;f.ios=static_cast<unsigned char*>(ios);
    f.conversion=Version>=71 && Version<=100?reinterpret_cast<const TimeConversion*>(static_cast<const unsigned char*>(self)+2*sizeof(void*)):nullptr;
    f.text=text;f.size=count;f.widened=nullptr;f.dest={dest.failed,dest.stream};
    put_integer<Unit>(f);
    dest.failed=f.dest.failed;*result=dest;return result;
}
}
EXPORT int __cdecl iput_storage(IntegerOutput* f,void* space){
    return f->kind?prepare_integer(*f,static_cast<Wide*>(space)):prepare_integer(*f,static_cast<unsigned char*>(space));
}
#define IPUT_GROUP(tag,Unit) \
    EXPORT int __cdecl iput_group##tag(IntegerOutput* f,FacetObject* punct,const signed char* pattern,FieldSize len){ \
        return write_integer<Unit>(*f,punct,pattern,len);}
IPUT_GROUP(8,unsigned char) IPUT_GROUP(16,Wide)
#undef IPUT_GROUP

#define IPUT_STATIC(ver,k,It,Unit) \
    EXPORT It* __cdecl iput##ver##_##k(It* out,It dest,void* ios,Unit fill,char* text,FieldSize size){ \
        return integer_output<ver,k>(nullptr,out,dest,ios,fill,text,size);}
#define IPUT_MEMBER(ver,k,It,Unit) \
    EXPORT It* __cdecl iput##ver##_##k(const void* self,It* out,It dest,void* ios,Unit fill,char* text,FieldSize size){ \
        return integer_output<ver,k>(self,out,dest,ios,fill,text,size);}
#define IPUT_SET(ver,It,fn) fn(ver,0,It,unsigned char) fn(ver,1,It,Wide) fn(ver,2,It,Wide)
IPUT_STATIC(60,0,NumDest,unsigned char) IPUT_STATIC(60,1,NumDest,Wide)
#ifdef __i386__
IPUT_SET(70,NumDest,IPUT_STATIC) IPUT_SET(71,NumDest,IPUT_MEMBER)
#endif
IPUT_SET(80,NumDest80,IPUT_MEMBER) IPUT_SET(90,NumDest,IPUT_MEMBER) IPUT_SET(100,NumDest,IPUT_MEMBER)
IPUT_SET(110,NumDest,IPUT_MEMBER) IPUT_SET(120,NumDest,IPUT_MEMBER) IPUT_SET(140,NumDest,IPUT_MEMBER)
#undef IPUT_SET
#undef IPUT_MEMBER
#undef IPUT_STATIC
