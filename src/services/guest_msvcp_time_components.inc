// do_get_time 與 do_get_year 的輸入迭代器以值傳入，輸出保留解析後的前瞻字元。
namespace {
template<class Unit>
__attribute__((noinline)) static void read_time_component(const LegacyTimeGetFacet* self,void* first,void* last,
        void* ios,int* state,int* tm,unsigned version,unsigned kind,bool year){
    auto type=version>=110?stream_ctype(version,kind,ios):nullptr;
    const auto number=[&](int high,int* destination,unsigned* consumed=nullptr){
        const int status=time_integer<Unit>(self,first,last,0,high,destination,type,version,consumed);
        *state|=status;
        return status;
    };
    if(year){
        int value=0;
        unsigned used=0;
        const int status=number(version==140?9999:2035,&value,&used);
        if(version==140){
            if(!(status&2))tm[5]=used>2?value-1900:value<69?value+100:value;
        }else if(!(*state&2)){
            if(value>=1900)value-=1900;
            else if(value>135)*state|=2;
            if(version>=100 || !(*state&2))tm[5]=value;
        }
        return;
    }
    const IntegerAlphabet<Unit> chars{self,type,version};
    const Unit colon=version>=110?static_cast<Unit>(':'):chars.widen(':');
    const auto stream=integer_stream<Unit>(version);
    auto& cursor=integer_cursor<Unit>(first,version);
    number(23,tm+2);
    for(int field=1;field>=0;--field){
        if(*state || (version>=110?chars.narrow(cursor.value)!=':':cursor.value!=colon)){
            *state|=2;
            break;
        }
        cursor.advance_with(stream.take);
        number(field==0 && version==140?60:59,tm+field);
    }
}
template<class Unit> struct OwnerTimeInput {void* owner;TimeInput<Unit> iter;};
}

#define TIME_COMPONENT(name,ver,tag,Unit,It,kind,year) \
    EXPORT It<Unit>* MEMBER name##ver##tag(const LegacyTimeGetFacet* self,It<Unit>* result,It<Unit> first,It<Unit> last, \
            void* ios,int* state,int* tm){ \
        read_time_component<Unit>(self,&first,&last,ios,state,tm,ver,kind,year); \
        *result=first;return result; \
    }
#define TIME_PAIR(ver,tag,Unit,It,kind) TIME_COMPONENT(clock,ver,tag,Unit,It,kind,false) TIME_COMPONENT(year,ver,tag,Unit,It,kind,true)
#define TIME_COMPONENTS(ver,It) TIME_PAIR(ver,d,unsigned char,It,0) TIME_PAIR(ver,w,Wide,It,2)
TIME_COMPONENTS(60,TimeInput)
#ifdef __i386__
TIME_COMPONENTS(70,TimeInput)
TIME_COMPONENTS(71,TimeInput)
#endif
TIME_COMPONENTS(80,OwnerTimeInput)
TIME_COMPONENTS(90,TimeInput)
TIME_COMPONENTS(100,TimeInput)
#define MODERN_COMPONENTS(ver) TIME_COMPONENTS(ver,TimeInput) TIME_PAIR(ver,g,Wide,TimeInput,1)
MODERN_COMPONENTS(110)
MODERN_COMPONENTS(120)
MODERN_COMPONENTS(140)
#undef MODERN_COMPONENTS
#undef TIME_COMPONENTS
#undef TIME_PAIR
#undef TIME_COMPONENT

namespace {
extern "C" __declspec(dllimport) FacetObject* __cdecl time_global_locale(bool);

// 同一欄同時比對簡稱與全名。候選完成後若另有較長前綴，繼續消耗輸入。
template<class Unit> struct NameCandidates {
    const Unit* cursor[24]; // 一般月份含十二對名稱。
    unsigned count=0;
    NameCandidates* next=nullptr;
};

template<class Unit,class Letter=Unit> struct NameReader {
    TimeInput<Unit>& first;
    TimeInput<Unit>& last;
    decltype(integer_stream<Unit>(0)) stream;
    FacetObject* type;
    Letter mark;

    bool equal(Letter candidate) const {
        if(!type)return candidate==first.value;
        using Lower=Letter (MEMBER *)(FacetObject*,Letter);
        const auto lower=reinterpret_cast<Lower>((*type)[sizeof(Letter)==1?4:8]);
        return lower(type,candidate)==lower(type,static_cast<Letter>(first.value));
    }
    int match(NameCandidates<Letter>* head){
        for(;;){
            int answer=-1,index=0;
            bool advance=false;
            for(auto* group=head;group;group=group->next){
                for(unsigned i=0;i<group->count;++i,++index){
                    auto& word=group->cursor[i];
                    if(!word)continue;
                    if(!*word || *word==mark){answer=index;word=nullptr;continue;}
                    first.refresh_with(stream.peek);
                    last.refresh_with(stream.peek);
                    if(bool(first.buffer)==bool(last.buffer) || !equal(*word))word=nullptr;
                    else{++word;advance=true;}
                }
            }
            if(!advance)return answer;
            first.advance_with(stream.take);
        }
    }
    int collect(const Letter* names,NameCandidates<Letter>& head,NameCandidates<Letter>& group){
        while(*names){
            if(group.count==sizeof(group.cursor)/sizeof(*group.cursor)){
                NameCandidates<Letter> more;
                group.next=&more;
                return collect(names,head,more);
            }
            group.cursor[group.count++]=++names;
            while(*names && *names!=mark)++names;
        }
        return match(&head);
    }
};
template<class Unit>
__attribute__((noinline)) static void read_time_name(const LegacyTimeGetFacet* facet,void* begin,void* end,
        int* state,int* tm,unsigned version,unsigned kind,bool month){
    const auto names=static_cast<const Unit*>(month?facet->months:facet->days);
    auto type=version==140?take_locale_ctype(140,kind,time_global_locale(true)):nullptr;
    NameReader<Unit> reader{integer_cursor<Unit>(begin,version),integer_cursor<Unit>(end,version),
                            integer_stream<Unit>(version),type,*names};
    NameCandidates<Unit> candidates;
    const int found=reader.collect(names,candidates,candidates);
    if(found<0)*state|=2;
    else tm[month?4:6]=found/2;
}
}
#define TIME_NAME_FIELD(name,ver,tag,Unit,It,kind,month) \
    EXPORT It<Unit>* MEMBER name##ver##tag(const LegacyTimeGetFacet* self,It<Unit>* result,It<Unit> first,It<Unit> last, \
            void*,int* state,int* tm){ \
        read_time_name<Unit>(self,&first,&last,state,tm,ver,kind,month);*result=first;return result; \
    }
#define NAME_PAIR(ver,tag,Unit,It,kind) TIME_NAME_FIELD(weekday,ver,tag,Unit,It,kind,false) TIME_NAME_FIELD(month,ver,tag,Unit,It,kind,true)
#define NAME_FIELDS(ver,It) NAME_PAIR(ver,d,unsigned char,It,0) NAME_PAIR(ver,w,Wide,It,2)
NAME_FIELDS(60,TimeInput)
NAME_FIELDS(80,OwnerTimeInput)
NAME_FIELDS(90,TimeInput)
NAME_FIELDS(100,TimeInput)
NAME_FIELDS(110,TimeInput)
NAME_FIELDS(140,TimeInput)
NAME_PAIR(140,g,Wide,TimeInput,1)
#undef NAME_FIELDS
#undef NAME_PAIR
#undef TIME_NAME_FIELD
