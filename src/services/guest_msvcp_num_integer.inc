// 數值欄位藉由原迭代器的 sgetc／sbumpc 讀取，不保留串流資料的副本。
namespace {
extern "C" __declspec(dllimport) __UINTPTR_TYPE__ __cdecl LookupFieldPunct(unsigned,unsigned,void*,bool);
extern "C" __declspec(dllimport) void __cdecl ThrowFieldBadCast();
extern "C" __declspec(dllimport) int __cdecl WithFieldGrouping(unsigned,unsigned,void*,void*);
using FieldSize=__SIZE_TYPE__;
struct IntegerField {
    alignas(void*) unsigned char string[40]; // 可容納 VC6 的共用字串及不同世代的短字串。
    unsigned char local_groups[32];
    unsigned version,kind,flags;
    bool stream_value;
    bool floating{};
    int* hex_scale{};
    const void* self;
    char* output;
    void* begin;
    void* end;
    FacetObject* locale;
};
static constexpr char field_atoms[]="0123456789ABCDEFabcdef-+Xx";
struct GroupWindow {
    const signed char* pattern;
    unsigned char* window;
    FieldSize length,slots,count{},next{};
    unsigned left{},errors{};
    unsigned version;
    bool mismatch(unsigned actual,signed char expected,bool first)const{
        if(expected==127 || (version>=140 && expected<=0))return false;
        return first?static_cast<int>(actual)>expected:static_cast<int>(actual)!=expected;
    }
    void append(unsigned size){
        if(!count)left=size;
        else{
            if(count>slots && mismatch(window[next],pattern[length-1],false))
                errors|=1U<<((count-slots)&1);
            window[next]=static_cast<unsigned char>(size);
            if(++next==slots)next=0;
        }
        ++count;
    }
    bool valid()const{
        const bool alternate=version==60;
        if(errors&(alternate?1U<<((count-1)&1):3U))return false;
        auto pos=next;
        const auto kept=count-1<slots?count-1:slots;
        for(FieldSize offset=0;offset<kept;++offset){
            pos=pos?pos-1:slots-1;
            if(alternate && (offset&1))continue;
            const auto index=alternate?offset/2:offset;
            if(mismatch(window[pos],pattern[index<length?index:length-1],false))return false;
        }
        const auto offset=count-1;
        const auto index=alternate?offset/2:offset;
        return (alternate && (offset&1)) || !mismatch(left,pattern[index<length?index:length-1],true);
    }
};
template<class Unit> __attribute__((noinline)) static int parse_integer_field(IntegerField* field,FacetObject* punct,
        const signed char* pattern,FieldSize length,unsigned char* storage){
    const auto version=field->version;
    const bool modern=version>=110,latest=version>=140;
    const auto& conversion=[&]() -> const TimeConversion*{
        return version>=71 && !modern && field->kind==2?reinterpret_cast<const TimeConversion*>(
            static_cast<const unsigned char*>(field->self)+2*sizeof(void*)):nullptr;
    }();
    Unit separator{};
    if(punct && (version<80 || length)){
        using Method=Unit (MEMBER *)(FacetObject*);
        separator=reinterpret_cast<Method>((*punct)[modern?4:2])(punct);
    }
    Unit atoms[sizeof(field_atoms)];
    if(modern){
        _lock_locales();
        const auto type=LookupCtype(version,field->kind,field->locale);
        _unlock_locales();
        if(type<=1)ThrowCtypeError(static_cast<unsigned>(type));
        auto ctype=reinterpret_cast<FacetObject*>(type);
        using Widen=const char* (MEMBER *)(FacetObject*,const char*,const char*,Unit*);
        reinterpret_cast<Widen>((*ctype)[sizeof(Unit)==1?7:11])(ctype,field_atoms,field_atoms+sizeof(field_atoms)-!latest,atoms);
    }else{
        for(unsigned i=0;i<sizeof(field_atoms);++i){
            const char c=field_atoms[i];
            atoms[i]=conversion?time_legacy_wide(*conversion,c):static_cast<unsigned char>(c);
        }
    }
    auto& first=integer_cursor<Unit>(field->begin,version);
    auto& last=integer_cursor<Unit>(field->end,version);
    const auto stream=integer_stream<Unit>(version);
    const auto more=[&]{first.refresh_with(stream.peek);last.refresh_with(stream.peek);return bool(first.buffer)!=bool(last.buffer);};
    const auto take=[&]{first.advance_with(stream.take);};
    bool invalid=false;
    const auto leading=[&]{if(latest && separator)while(more() && first.value==separator){take();invalid=true;}};
    leading();
    auto* out=field->output;
    if(more() && (first.value==atoms[23] || first.value==atoms[22])){
        *out++=first.value==atoms[23]?'+':'-';take();
    }
    leading();
    const auto flags=field->flags&0xe00U;
    int base=flags==0x400U?8:flags==0x800U?16:flags?10:0;
    bool seen=false,nonzero=false;
    if(more() && first.value==atoms[0]){
        seen=true;take();
        if(more() && (first.value==atoms[24] || first.value==atoms[25]) && (!base || base==16)){
            base=16;seen=false;take();
        }else if(!base)base=8;
    }
    const unsigned digits=base==16?22:base==8?8:10;
    static constexpr signed char empty=0;
    if(!length){pattern=&empty;length=1;}
    if(!latest){
        FieldSize used=1;
        while(used<length && pattern[used-1]!=127 && pattern[used]>0)++used;
        length=used;
    }
    GroupWindow groups{pattern,storage,length,version==60?2*length:length,0,0,0,0,version};
    unsigned group=seen;
    while(more()){
        unsigned index=0;
        if(modern){while(index<digits && atoms[index]!=first.value)++index;}
        else{
            char c=static_cast<char>(first.value);
            if(conversion)c=time_legacy_byte(*conversion,first.value);
            else if(sizeof(Unit)>1 && (version==60 || (version==70 && field->kind==2)))c=static_cast<char>(time_current_wctob(first.value));
            while(index<digits && field_atoms[index]!=c)++index;
        }
        if(index<digits){
            seen=true;
            if((nonzero || index) && out<field->output+31){*out++=field_atoms[index];nonzero=true;}
            if(group<127)++group;
        }else if(!separator || separator!=first.value)break;
        else if(!group){if(!latest)break;invalid=true;}
        else{groups.append(group);group=0;}
        take();
    }
    if(groups.count){
        if(group){groups.append(group);invalid|=!groups.valid();}
        else invalid=true;
    }
    if(!seen || (invalid && !field->stream_value))out=field->output;
    else if(!nonzero)*out++='0';
    *out=0;return base|(invalid && field->stream_value?0x100:0);
}
static int integer_field(unsigned version,unsigned kind,const void* self,char* output,void* begin,void* end,
                         unsigned flags,FacetObject** loc,bool stream_value=false){
    IntegerField field;field.stream_value=stream_value;
    field.version=version;field.kind=kind;field.flags=flags;field.self=self;
    field.output=output;field.begin=begin;field.end=end;field.locale=loc[version==140];
    _lock_locales();
    const auto facet=LookupFieldPunct(version,kind,field.locale,false);
    _unlock_locales();
    if(facet==1)ThrowFieldBadCast();
    if(facet)return WithFieldGrouping(version,kind,reinterpret_cast<void*>(facet),&field);
    return kind?parse_integer_field<Wide>(&field,nullptr,nullptr,0,field.local_groups):
                parse_integer_field<unsigned char>(&field,nullptr,nullptr,0,field.local_groups);
}
}
// operator>> 另帶回分組錯誤，讓新式 CRT 先寫數值再設 failbit。公開 _Getifld 仍回傳空欄位。
EXPORT int __cdecl num_stream_integer(unsigned ver,unsigned kind,const void* self,char* out,void* first,void* last,unsigned flags,FacetObject** loc){
    return integer_field(ver,kind,self,out,first,last,flags,loc,true);
}
namespace {
template<class Unit> static int parse_float_field(IntegerField&,FacetObject*,const signed char*,FieldSize,unsigned char*);
}
#define NUM_PARSE(tag,Unit) \
    EXPORT int __cdecl num_field_parse##tag(IntegerField* field,FacetObject* punct,const signed char* pattern,FieldSize len,unsigned char* groups){ \
        if(field->floating)return parse_float_field<Unit>(*field,punct,pattern,len,groups?groups:field->local_groups); \
        return parse_integer_field<Unit>(field,punct,pattern,len,groups?groups:field->local_groups); \
    }
NUM_PARSE(8,unsigned char)
NUM_PARSE(16,Wide)
#undef NUM_PARSE
#define NUM_STATIC(ver,kind) \
    EXPORT int __cdecl nf##ver##_##kind(char* out,void* first,void* last,unsigned flags,FacetObject** loc){return integer_field(ver,kind,nullptr,out,first,last,flags,loc);}
#define NUM_MEMBER(ver,kind) \
    EXPORT int __cdecl nf##ver##_##kind(const void* self,char* out,void* first,void* last,unsigned flags,FacetObject** loc){return integer_field(ver,kind,self,out,first,last,flags,loc);}
#define NUM_UNITS(ver,fn) fn(ver,0) fn(ver,1) fn(ver,2)
NUM_STATIC(60,0) NUM_STATIC(60,1)
#ifdef __i386__
NUM_UNITS(70,NUM_STATIC)
NUM_UNITS(71,NUM_MEMBER)
#endif
NUM_UNITS(80,NUM_MEMBER) NUM_UNITS(90,NUM_MEMBER) NUM_UNITS(100,NUM_MEMBER)
NUM_UNITS(110,NUM_MEMBER) NUM_UNITS(120,NUM_MEMBER) NUM_UNITS(140,NUM_MEMBER)
#undef NUM_UNITS
#undef NUM_MEMBER
#undef NUM_STATIC
