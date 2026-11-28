namespace {
enum class DatePart {Day,Month,Year};
enum class DateOrder : int {Unspecified,DayMonthYear,MonthDayYear,YearMonthDay,YearDayMonth};

template<class Unit,class It> struct DateReader {
    const LegacyTimeGetFacet* self;
    It& first;
    It& last;
    void* ios;
    int* state;
    int* tm;
    unsigned version;
    IntegerAlphabet<Unit> alphabet;
    decltype(integer_stream<Unit>(0)) stream;
    unsigned order_slot() const {return version>=110?3:1;}
    TimeInput<Unit>& cursor(){return integer_cursor<Unit>(&first,version);}
    bool at_end(){
        auto& end=integer_cursor<Unit>(&last,version);
        cursor().refresh_with(stream.peek);end.refresh_with(stream.peek);
        return bool(cursor().buffer)==bool(end.buffer);
    }
    void advance(){cursor().advance_with(stream.take);}
    Unit peek(){auto& input=cursor();input.refresh_with(stream.peek);return input.value;}
    void field(unsigned slot){
        using Function=It* (MEMBER *)(const LegacyTimeGetFacet*,It*,It,It,void*,int*,int*);
        const auto method=reinterpret_cast<Function>(self->methods[order_slot()+slot]);
        alignas(16) It result;
        method(self,&result,first,last,ios,state,tm);first=result;
    }
    void number(int low,int high,int* target){
        *state|=time_integer<Unit>(self,&first,&last,low,high,target,alphabet.type,version);
    }
    bool digit(){
        const Unit value=peek();
        if(version>=110)return alphabet.classify(value,4);
        const unsigned zero=alphabet.widen('0'),nine=version==70?alphabet.widen('9'):zero+9;
        return value>=zero && value<=nine;
    }
    bool space(Unit c){return version>=110?alphabet.classify(c,8):c==alphabet.widen(' ');}
    bool separator_input(){
        if(version>=90)return !at_end();
        cursor().refresh_with(stream.peek);
        return cursor().buffer!=nullptr;
    }
    void skip_separator(){
        while(separator_input() && space(peek()))advance();
        if(!separator_input())return;
        const Unit c=peek();
        if(version>=110){
            const char byte=alphabet.narrow(c);
            if(byte==':' || byte==',' || byte=='/')advance();
        }else if(c==alphabet.widen(':') || c==alphabet.widen(',') || c==alphabet.widen('/'))advance();
        while(separator_input() && space(peek()))advance();
    }
    void part(DatePart which){
        if(which==DatePart::Year)field(5);
        else if(which==DatePart::Day)number(1,31,tm+3);
        else{
            number(1,12,tm+4);
            tm[4]=static_cast<int>(static_cast<unsigned>(tm[4])-1);
        }
    }
    void vc6(){
        field(4);
        if(*state || peek()!=alphabet.widen(' ')){*state|=2;return;}
        advance();number(1,31,tm+3);
        if(*state || peek()!=alphabet.widen(',')){*state|=2;return;}
        advance();
        if(at_end() || peek()!=alphabet.widen(' ')){*state|=2;return;}
        advance();field(5);
    }
    void ordered(){
        using Query=DateOrder (MEMBER *)(const LegacyTimeGetFacet*);
        auto order=reinterpret_cast<Query>(self->methods[order_slot()])(self);
        if(order==DateOrder::Unspecified)order=DateOrder::MonthDayYear;
        const bool early=version<=80;
        if(early || !at_end()){
            if(!digit()){field(4);order=DateOrder::MonthDayYear;}
            else part(order==DateOrder::MonthDayYear?DatePart::Month:order==DateOrder::DayMonthYear?DatePart::Day:DatePart::Year);
        }
        for(unsigned column=1;column<=2;++column){
            if(early && *state)break;
            skip_separator();
            if(!early && at_end()){if(column==2)*state|=2;continue;}
            if(!digit()){
                if(column==1?order==DateOrder::MonthDayYear:order!=DateOrder::YearDayMonth){*state|=2;continue;}
                field(4);
                if(column==1 && order==DateOrder::YearDayMonth)order=DateOrder::YearMonthDay;
            }else if(column==1){
                part(order==DateOrder::DayMonthYear || order==DateOrder::YearMonthDay?DatePart::Month:DatePart::Day);
            }else{
                part(order==DateOrder::YearDayMonth?DatePart::Month:order==DateOrder::YearMonthDay?DatePart::Day:DatePart::Year);
            }
        }
    }
};
template<class Unit,class It>
__attribute__((noinline)) static It* read_date(const LegacyTimeGetFacet* self,It* result,It& first,It& last,
        void* ios,int* state,int* tm,unsigned version,unsigned kind){
    auto type=version>=110?stream_ctype(version,kind,ios):nullptr;
    DateReader<Unit,It> reader{self,first,last,ios,state,tm,version,{self,type,version},integer_stream<Unit>(version)};
    if(version==60)reader.vc6();else reader.ordered();
    if(reader.at_end())*state|=1;
    *result=first;return result;
}
}
#define DATE_FIELD(ver,tag,Unit,It,kind) \
    EXPORT It<Unit>* MEMBER date##ver##tag(const LegacyTimeGetFacet* self,It<Unit>* result,It<Unit> first,It<Unit> last, \
            void* ios,int* state,int* tm){return read_date<Unit>(self,result,first,last,ios,state,tm,ver,kind);}
#define DATE_FIELDS(ver,It) DATE_FIELD(ver,d,unsigned char,It,0) DATE_FIELD(ver,w,Wide,It,2)
DATE_FIELDS(60,TimeInput)
#ifdef __i386__
DATE_FIELDS(70,TimeInput)
DATE_FIELDS(71,TimeInput)
#endif
DATE_FIELDS(80,OwnerTimeInput)
DATE_FIELDS(90,TimeInput)
DATE_FIELDS(100,TimeInput)
#define MODERN_DATE(ver) DATE_FIELDS(ver,TimeInput) DATE_FIELD(ver,g,Wide,TimeInput,1)
MODERN_DATE(110)
MODERN_DATE(120)
MODERN_DATE(140)
#undef MODERN_DATE
#undef DATE_FIELDS
#undef DATE_FIELD
