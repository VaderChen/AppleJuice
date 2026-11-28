#include "msvcp_string_abi.hpp"
// 每一代 _Fput 收到的都是 CRT 已格式化的浮點文字。客體保留原迭代器及 locale 的虛擬派送。
namespace {
struct DecimalConvention { const char* decimal_point; };
extern "C" __declspec(dllimport) const DecimalConvention* __cdecl output_localeconv();

extern "C" __declspec(dllimport) void __cdecl output_length_error();
struct FloatOutput : NumericOutput {
    const char* source;
    FieldSize size,before,after,trailing,prefix,point,exponent;
    char radix;
    unsigned zero,separator;
    FacetObject* type;
    FacetObject* punct;
    const signed char* groups;
    FieldSize group_length,boundary,capacity;
    void* storage;
};

static FieldSize field_offset(const char* s,FieldSize size,char first,char second){
    FieldSize i=0;
    while(i<size && s[i]!=first && s[i]!=second)++i;
    return i;
}
template<class Unit> struct FloatWriter {
    FloatOutput& f;
    decltype(numeric_writer<Unit>(0)) write;
    explicit FloatWriter(FloatOutput& field):f(field),write(numeric_writer<Unit>(field.version)){}
    void put(Unit value){emit_numeric_unit(f.dest,value,write);}
    void repeat(Unit value,FieldSize count){while(count){put(value);--count;}}
    void bytes(const char* text,FieldSize size){
        // 舊版先找出一組的邊界，再逐字寫入。overflow 可以改動尚未輸出的字元。
        FieldSize i=0;
        while(i<size){
            auto end=i;
            const auto marker=f.version<80?',':'\0';
            while(end<size && (f.version<=70 || text[end]!=marker))++end;
            while(i<end)put(output_byte<Unit>(f,text[i++]));
            if(i<size){++i;if(f.separator)put(static_cast<Unit>(f.separator));}
        }
    }
    template<class EmitPrefix>
    FieldSize leading(FieldSize size,EmitPrefix prefix){
        const auto padding=output_padding(f,size);
        const auto align=f.flags()&0x1c0U;
        if(align==0x40)return padding;
        if(align==0x100)prefix();
        repeat(static_cast<Unit>(f.fill),padding);
        return 0;
    }
    void finish(FieldSize trailing){
        f.reset_width();
        repeat(static_cast<Unit>(f.fill),trailing);
    }
};
template<class Unit> static void emit_legacy_float(FloatOutput& f,const char* text,FieldSize size){
    FloatWriter<Unit> writer(f);
    const auto tail=writer.leading(size+f.before+f.after+f.trailing,[&]{
        if(f.prefix && size){writer.put(output_byte<Unit>(f,*text++));--size;}
    });
    if(f.version<=70)f.radix=output_localeconv()->decimal_point[0];
    const auto point=field_offset(text,size,f.radix,f.radix);
    if(point<size){
        if(f.version<=70)f.punct=output_punct(f,true);
        writer.bytes(text,point);
        writer.repeat(static_cast<Unit>(f.zero),f.before);
        writer.put(punctuation_unit<Unit>(f.punct,1,'.'));
        writer.repeat(static_cast<Unit>(f.zero),f.after);
        text+=point+1;size-=point+1;
    }
    const auto exp=field_offset(text,size,'e','e');
    if(exp<size){
        writer.bytes(text,exp);
        writer.repeat(static_cast<Unit>(f.zero),f.trailing);f.trailing=0;
        writer.put(output_byte<Unit>(f,(f.flags()&4)?'E':'e'));
        text+=exp+1;size-=exp+1;
    }
    writer.bytes(text,size);
    writer.repeat(static_cast<Unit>(f.zero),f.trailing);
    writer.finish(tail);
}

// 由尾端展開文字，原有字元只搬動一次。舊版沒有小數點時，分組字串的縮放零附在尾端。
template<class Unit> static FieldSize expand_float(FloatOutput& f,Unit* text){
    const bool point=f.point<f.size,modern=f.version>=110;
    const auto before_at=point?f.point:modern?f.exponent:f.size;
    const auto after=point?f.after:0;
    const auto trailing=(point || f.version==71)?f.trailing:0;
    const auto length=f.size+f.before+after+trailing;
    FieldSize out=length;
    auto zeros=[&](FieldSize count){while(count){text[--out]=static_cast<Unit>(f.zero);--count;}};
    for(auto i=f.size;;--i){
        if(i==f.exponent)zeros(trailing);
        if(point && i==f.point+1)zeros(after);
        if(i==before_at)zeros(f.before);
        if(!i)break;
        --out;text[out]=text[i-1];
    }
    return length;
}

static FieldSize checked_field_size(FieldSize current,FieldSize extra,FieldSize limit){
    if(current>limit || extra>limit-current){output_length_error();__builtin_unreachable();}
    return current+extra;
}
// groupstring 只配置實際使用的空間。超過 basic_string 的上限時保留 length_error。
static FieldSize grouped_float_size(FloatOutput& f,FieldSize unit){
    const auto limit=x64arm::msvcp_string_abi::maximum(~FieldSize(0),static_cast<unsigned>(unit),false);
    const bool point=f.point<f.size,modern=f.version>=110;
    const auto trailing=point || f.version==71?f.trailing:0;
    const auto count=checked_field_size(checked_field_size(checked_field_size(f.size,trailing,limit),
                                        point?f.after:0,limit),f.before,limit);
    if(modern)f.boundary=(point?f.point:f.exponent)+f.before;
    else{
        auto edge=field_offset(f.source,f.size,f.radix,'e');
        edge=field_offset(f.source,edge,'\0','\0');
        f.boundary=edge;
        if(f.exponent<=edge)f.boundary+=trailing;
        if((point?f.point:f.size)<=edge)f.boundary+=f.before;
    }
    auto groups=walk_numeric_groups(f.boundary,f.prefix,f.groups,f.group_length,[](FieldSize,FieldSize){});
    return checked_field_size(count,groups,limit);
}

template<class Unit> static void emit_modern_float(FloatOutput& f){
    auto text=static_cast<Unit*>(f.storage);
    const auto count=expand_float(f,text);
    const auto size=insert_groups(text,count,f.boundary,f.prefix,static_cast<Unit>(f.separator),f.groups,f.group_length,false);
    FloatWriter<Unit> writer(f);
    FieldSize at=0;
    const auto tail=writer.leading(size,[&]{while(at<f.prefix)writer.put(text[at++]);});
    while(at<size)writer.put(text[at++]);
    writer.finish(tail);
}
template<class Unit> static void emit_grouped_legacy(FloatOutput& f,char* text){
    for(FieldSize i=0;i<f.size;++i)text[i]=f.source[i];
    const auto count=expand_float(f,text);
    const auto size=insert_groups(text,count,f.boundary,f.prefix,f.version==71?',':'\0',f.groups,f.group_length,false);
    f.before=f.trailing=0;
    if(f.point<f.size || f.version==71)f.after=0;
    emit_legacy_float<Unit>(f,text,size);
}
template<class Unit> static int with_float_storage(FloatOutput&,Unit*);
template<class Unit> __attribute__((noinline)) static void reserve_float(FloatOutput& f,FieldSize length){
    const auto unit=f.version>=110?sizeof(Unit):1;
    if(f.storage && length<=f.capacity){emit_modern_float<Unit>(f);return;}
    alignas(void*) Unit local[160];
    const auto slots=sizeof(local)/unit;
    if(length<slots){
        f.capacity=slots-1;with_float_storage(f,local);
    }else{
        f.capacity=length;WithOutputStorage(&f,(length+1)*unit,true);
    }
}
template<class Unit> static int grouped_float(FloatOutput& f,FacetObject* punct,const signed char* groups,FieldSize length){
    const bool modern=f.version>=110;
    f.punct=punct;f.groups=groups;f.group_length=length;
    f.separator=punctuation_unit<Unit>(punct,modern?4:2,',');
    if(modern){
        if(f.point<f.size)static_cast<Unit*>(f.storage)[f.point]=punctuation_unit<Unit>(punct,3,'.');
        reserve_float<Unit>(f,grouped_float_size(f,sizeof(Unit)));return 0;
    }
    f.zero=output_byte<Unit>(f,'0');
    f.prefix=f.size && (f.source[0]=='-' || f.source[0]=='+');
    f.radix=output_localeconv()->decimal_point[0];
    f.exponent=field_offset(f.source,f.size,'e','e');
    f.point=field_offset(f.source,f.size,f.radix,f.radix);
    if(f.version>=80 && f.point==f.size)f.trailing=0;
    if(length && groups[0]>0 && groups[0]!=127)reserve_float<Unit>(f,grouped_float_size(f,1));
    else emit_legacy_float<Unit>(f,f.source,f.size);
    return 0;
}
template<class Unit> static void lookup_float_group(FloatOutput& f){
    if(auto punct=output_punct(f,true))WithOutputGrouping(f.version,f.kind,punct,&f,true);
    else grouped_float<Unit>(f,nullptr,nullptr,0);
}
template<class Unit> static int with_float_storage(FloatOutput& f,Unit* data){
    if(f.version<110){emit_grouped_legacy<Unit>(f,reinterpret_cast<char*>(data));return 0;}
    if(f.storage){
        const auto previous=static_cast<const Unit*>(f.storage);
        for(FieldSize i=0;i<f.size;++i)data[i]=previous[i];
        f.storage=data;emit_modern_float<Unit>(f);return 0;
    }
    f.storage=data;
    volatile Unit* initial=data;for(FieldSize i=0;i<=f.size;++i)initial[i]=0;
    using Widen=const char* (MEMBER *)(FacetObject*,const char*,const char*,Unit*);
    reinterpret_cast<Widen>((*f.type)[sizeof(Unit)==1?7:11])(f.type,f.source,f.source+f.size,data);
    lookup_float_group<Unit>(f);
    return 0;
}

template<class Unit> __attribute__((noinline)) static void put_float(FloatOutput& f){
    if(f.version>=71 && f.version<=100){lookup_float_group<Unit>(f);return;}
    f.prefix=f.size && (f.source[0]=='-' || f.source[0]=='+');
    if(f.version<=70){
        f.zero=output_byte<Unit>(f,'0');f.separator=0;
        emit_legacy_float<Unit>(f,f.source,f.size);return;
    }
    const bool hex=(f.flags()&0x3000)==0x3000;
    if(hex && f.size-f.prefix>=2 && f.source[f.prefix]=='0' &&
        (f.source[f.prefix+1]=='x' || f.source[f.prefix+1]=='X'))f.prefix+=2;
    f.exponent=field_offset(f.source,f.size,hex?'p':'e',hex?'P':'E');
    f.radix=output_localeconv()->decimal_point[0];
    f.point=field_offset(f.source,f.size,f.radix,f.radix);
    f.type=stream_ctype(f.version,f.kind,f.ios);
    f.zero='0';
    if(f.version<140){
        using Widen=Unit (MEMBER *)(FacetObject*,char);
        f.zero=reinterpret_cast<Widen>((*f.type)[sizeof(Unit)==1?8:12])(f.type,'0');
    }
    const auto limit=x64arm::msvcp_string_abi::maximum(~FieldSize(0),static_cast<unsigned>(sizeof(Unit)),false);
    reserve_float<Unit>(f,checked_field_size(f.size,0,limit));
}
template<class It,class Unit> __attribute__((noinline))
static It* float_output(unsigned version,unsigned kind,const void* self,It* result,It dest,void* ios,
                        Unit fill,const char* text,FieldSize before,FieldSize after,FieldSize trailing,FieldSize count){
    FloatOutput f;
    f.version=version;f.kind=kind;f.fill=fill;f.ios=static_cast<unsigned char*>(ios);f.dest={dest.failed,dest.stream};
    f.conversion=version>=71 && version<=100?reinterpret_cast<const TimeConversion*>(static_cast<const unsigned char*>(self)+2*sizeof(void*)):nullptr;
    f.storage=nullptr;f.capacity=0;f.source=text;f.before=before;f.after=after;f.trailing=trailing;f.size=count;
    put_float<Unit>(f);
    dest.failed=f.dest.failed;*result=dest;return result;
}
}

EXPORT int __cdecl fput_storage(FloatOutput* f,void* data){
    return f->kind?with_float_storage(*f,static_cast<Wide*>(data)):with_float_storage(*f,static_cast<unsigned char*>(data));
}
#define FPUT_GROUP(tag,Unit) \
    EXPORT int __cdecl fput_group##tag(FloatOutput* f,FacetObject* punct,const signed char* pattern,FieldSize size){ \
        return grouped_float<Unit>(*f,punct,pattern,size);}
FPUT_GROUP(8,unsigned char) FPUT_GROUP(16,Wide)
#undef FPUT_GROUP
#define FPUT6(ver,k,It,Unit) \
    EXPORT It* __cdecl fput##ver##_##k(It* result,It dest,void* ios,Unit fill,const char* text,FieldSize zeros,FieldSize n){ \
        return float_output(ver,k,nullptr,result,dest,ios,fill,text,0,0,zeros,n);}
#define FPUT7(ver,k,It,Unit) \
    EXPORT It* __cdecl fput##ver##_##k(It* result,It dest,void* ios,Unit fill,const char* text,FieldSize before,FieldSize after,FieldSize trailing,FieldSize n){ \
        return float_output(ver,k,nullptr,result,dest,ios,fill,text,before,after,trailing,n);}
#define FPUT_MEMBER(ver,k,It,Unit) \
    EXPORT It* __cdecl fput##ver##_##k(const void* self,It* result,It dest,void* ios,Unit fill,const char* text,FieldSize before,FieldSize after,FieldSize trailing,FieldSize n){ \
        return float_output(ver,k,self,result,dest,ios,fill,text,before,after,trailing,n);}
#define FPUT14(ver,k,It,Unit) \
    EXPORT It* __cdecl fput##ver##_##k(const void* self,It* result,It dest,void* ios,Unit fill,const char* text,FieldSize n){ \
        return float_output(ver,k,self,result,dest,ios,fill,text,0,0,0,n);}
#define FPUT_SET(ver,It,fn) fn(ver,0,It,unsigned char) fn(ver,1,It,Wide) fn(ver,2,It,Wide)
FPUT6(60,0,NumDest,unsigned char) FPUT6(60,1,NumDest,Wide)
#ifdef __i386__
FPUT_SET(70,NumDest,FPUT7) FPUT_SET(71,NumDest,FPUT_MEMBER)
#endif
FPUT_SET(80,NumDest80,FPUT_MEMBER) FPUT_SET(90,NumDest,FPUT_MEMBER) FPUT_SET(100,NumDest,FPUT_MEMBER)
FPUT_SET(110,NumDest,FPUT_MEMBER) FPUT_SET(120,NumDest,FPUT_MEMBER) FPUT_SET(140,NumDest,FPUT14)
#undef FPUT_SET
#undef FPUT14
#undef FPUT_MEMBER
#undef FPUT7
#undef FPUT6
