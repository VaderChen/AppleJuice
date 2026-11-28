// 各版 time_get 共用欄位解析。組合格式會重新取得串流的 ctype 並呼叫客體的虛擬 do_get。
namespace {
template<class Unit,bool Old>
__attribute__((noinline)) static void time_specifier(TimeReader<Unit,Old>& reader,char spec,unsigned kind){
    using It=TimeInput<Unit,Old>;
    const auto version=reader.version;
    const auto self=reinterpret_cast<const LegacyTimeGetFacet*>(reader.self);
    int& state=*reader.state;
    auto* tm=static_cast<int*>(reader.date);
    const bool newest=version==140;
    if(newest)state=0;
    const auto number=[&](int low,int high,int& target){
        state|=time_integer<Unit>(self,&reader.current,&reader.last,low,high,&target,reader.type,version);
        return !(state&2);
    };
    const auto field=[&](unsigned slot){
        using Method=It* (MEMBER *)(void***,It*,It,It,void*,int*,void*);
        const auto method=reinterpret_cast<Method>((*reader.self)[(Old?1:3)+slot]);
        alignas(16) It result;
        method(reader.self,&result,reader.current,reader.last,reader.ios,reader.state,tm);
        reader.current=result;
    };
    int value=0;
    const char* format=nullptr;
    switch(spec){
    case 'a':case 'A':field(3);break;
    case 'b':case 'B':case 'h':field(4);break;
    case 'Y':
        if(!newest)field(5);
        else if(number(0,9999,value))tm[5]=value-1900;
        break;
    case 'C':if(number(0,99,value))tm[5]=value*100-1900;break;
    case 'y':if(number(0,99,value))tm[5]=value<69?100+value:value;break;
    case 'd':case 'e':number(1,31,tm[3]);break;
    case 'm':if(number(1,12,value))tm[4]=value-1;break;
    case 'H':number(0,23,tm[2]);break;
    case 'I':
        if(!newest)number(0,11,tm[2]);
        else if(number(1,12,value))tm[2]=value==12?0:value;
        break;
    case 'M':number(0,59,tm[1]);break;
    case 'S':number(0,newest?60:59,tm[0]);break;
    case 'j':number(1,366,tm[7]);break;
    case 'U':case 'W':number(0,53,tm[7]);break;
    case 'w':number(0,6,tm[6]);break;
    case 'p':{
        // AM／PM 使用窄字元名稱，寬串流也依全域 ctype<char> 轉小寫。
        static constexpr unsigned char meridiem[]=":AM:am:PM:pm";
        auto type=newest?take_locale_ctype(version,0,time_global_locale(true)):nullptr;
        NameReader<Unit,unsigned char> names{integer_cursor<Unit>(&reader.current,version),
            integer_cursor<Unit>(&reader.last,version),integer_stream<Unit>(version),type,':'};
        NameCandidates<unsigned char> candidates;
        const int index=names.collect(meridiem,candidates,candidates);
        if(index<0)state|=2;
        else tm[2]=static_cast<int>(static_cast<unsigned>(tm[2])+(newest?(index>1?12:0):12*index));
        break;
    }
    case 'D':format="%m / %d / %y";break;
    case 'x':format=newest?"%m / %d / %y":"%d / %m / %y";break;
    case 'c':format=newest?"%a %b %e %T %Y":"%b %d %H : %M : %S %Y";break;
    case 'r':format="%I : %M : %S %p";break;
    case 'R':format="%H : %M";break;
    case 'T':case 'X':format=newest?"%H : %M : %S":"%H : %M : S";break;
    case 'n':case 't':format=" ";break;
    case '%':
        if(!newest || reader.at_end() || reader.specifier(reader.current.value)!='%')state|=2;
        else reader.current.advance();
        break;
    default:state|=2;break;
    }
    if(format){
        auto nested=reader;
        nested.type=stream_ctype(version,kind,reader.ios);
        nested.format(format);
        reader.current=nested.current;
    }
    if(reader.at_end())state|=1;
}
}

#define BASE_SPECIFIER(ver,tag,Unit,kind) \
    EXPORT TimeInput<Unit,(ver==100)>* MEMBER spec##ver##tag(void*** self,TimeInput<Unit,(ver==100)>* result, \
            TimeInput<Unit,(ver==100)> first,TimeInput<Unit,(ver==100)> last,void* ios,int* state,int* tm,char spec,char){ \
        auto type=ver>=110?stream_ctype(ver,kind,ios):nullptr; \
        TimeReader<Unit,(ver==100)> reader{self,first,last,ios,state,tm,type,ver}; \
        time_specifier(reader,spec,kind);*result=reader.current;return result; \
    }
#define BASE_SPECIFIERS(ver) BASE_SPECIFIER(ver,d,unsigned char,0) BASE_SPECIFIER(ver,g,Wide,1) BASE_SPECIFIER(ver,w,Wide,2)
BASE_SPECIFIERS(100)
BASE_SPECIFIERS(110)
BASE_SPECIFIERS(120)
BASE_SPECIFIERS(140)
#undef BASE_SPECIFIERS
#undef BASE_SPECIFIER
