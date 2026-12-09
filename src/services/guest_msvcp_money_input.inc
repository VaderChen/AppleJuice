// 使用原串流的前瞻與取字入口；_Getmfld 的兩個參照保留其客體快取及 VC8 容器指標。
CELL money_input_scope{},money_buffer_read[3][2][2]{},money_strings[3][2][4]{};
CELL money_parse[5]{},money_errno{},money_narrow{};
struct MoneyInput : Field {
    void *first,*last,*target;
    int* state;
    unsigned mode;
};
enum InputMode : unsigned {FieldResult,StringResult,AmountResult};
enum StringMethod : unsigned {Initialize,Destroy,Resize,Swap};
template<class Unit> struct MoneyCursor {
    void* stream;bool cached;Unit value;
    using Read=typename WriteResult<Unit>::Type (MEMBER *)(void*);
    void refresh(Read peek){
        if(cached)return;
        if(stream){
            auto next=peek(stream);
            if(next==static_cast<decltype(next)>(-1))stream=nullptr;
            else value=static_cast<Unit>(next);
        }
        cached=true;
    }
    void advance(Read take){
        if(stream && take(stream)==static_cast<typename WriteResult<Unit>::Type>(-1))stream=nullptr;
        cached=!stream;
    }
};
template<class Unit> struct MoneyReader {
    MoneyInput& f;Punct* punct;
    using Cursor=MoneyCursor<Unit>;
    using Read=typename Cursor::Read;
    Cursor &head,&tail;
    Read peek,take;
    Punct* classification{};
    View<Unit> sign{};
    Unit atoms[sizeof(money_atoms)]{};
    bool negative{};
    static Cursor& cursor(void* object,unsigned version){
        return *reinterpret_cast<Cursor*>(static_cast<unsigned char*>(object)+(version==80?sizeof(Word):0));
    }
    MoneyReader(MoneyInput& field,Punct* facet):f(field),punct(facet),
        head(cursor(f.first,f.version)),tail(cursor(f.last,f.version)),
        peek(reinterpret_cast<Read>(money_buffer_read[money_row(f.version)][sizeof(Unit)!=1][0])),
        take(reinterpret_cast<Read>(money_buffer_read[money_row(f.version)][sizeof(Unit)!=1][1])){}
    bool more(){head.refresh(peek);tail.refresh(peek);return bool(head.stream)!=bool(tail.stream);}
    void advance(){head.advance(take);}
    template<class Char> Word routine(StringMethod m)const{return money_strings[money_row(f.version)][sizeof(Char)!=1][m];}
    template<class Char> void init(void* object){
        reinterpret_cast<void* (MEMBER *)(void*,Word)>(routine<Char>(Initialize))(object,0);
    }
    template<class Char> void empty(unsigned slot){
        if(f.built&(1U<<slot)){
            reinterpret_cast<void* (MEMBER *)(void*)>(routine<Char>(Destroy))(f.strings[slot]);
            f.built&=~(1U<<slot);
        }
    }
    template<class Char> void create(unsigned slot){
        empty<Char>(slot);init<Char>(f.strings[slot]);f.built|=1U<<slot;
    }
    template<class Char> void resize(unsigned slot,Word n,Char ch){
        reinterpret_cast<void (MEMBER *)(void*,Word,Char)>(routine<Char>(Resize))(f.strings[slot],n,ch);
    }
    template<class Char> View<Char> view(unsigned slot){return string_view<Char>(f.strings[slot],f.version);}
    template<class Char> View<Char> get(unsigned slot,unsigned method){
        empty<Char>(slot);return text<Char>(f,punct,slot,method);
    }
    bool space(Unit c)const{
        if constexpr(sizeof(Unit)==1){
            if(!classification)return c==' ' || (c>=9 && c<=13);
            if(f.version>=120){
                const auto* masks=reinterpret_cast<const unsigned short* const*>(classification)[3];
                return (masks[c]&8)!=0;
            }
            return reinterpret_cast<bool (MEMBER *)(Punct*,short,char)>(money_byte_is)(classification,8,static_cast<char>(c));
        }else{
            using Is=bool (MEMBER *)(Punct*,short,Wide);
            auto method=classification?reinterpret_cast<Is>(classification->table[f.version>=120?4:2]):reinterpret_cast<Is>(money_default_wide_is);
            return method(classification,8,c);
        }
    }
    bool digit(Unit c)const{return f.version>=120?digit_index(atoms,c)<10:f.version<=70?old_digit(classification,c):c>='0' && c<='9';}
    void read_sign(){
        if(!more())return;
        bool had_positive=false;
        for(unsigned method=5;method<=6;++method){
            if(f.version<120 && !get<Unit>(2,method).size)continue;
            auto prefix=get<Unit>(2,method);
            if(method==5)had_positive=prefix.size!=0;
            else if(f.version>=120 && had_positive && !prefix.size)negative=true;
            if(!prefix.size || head.value!=prefix.data[0])continue;
            advance();sign=get<Unit>(1,method);if(method==6)negative=true;break;
        }
        empty<Unit>(2);
    }
    bool read_symbol(unsigned pos){
        const auto symbol=get<Unit>(2,4);
        const auto flags=*reinterpret_cast<unsigned*>(f.ios+x64arm::msvcp_ios::Layout{sizeof(Word),static_cast<unsigned>(f.version)}.flags());
        bool optional=false;
        if(f.version==60)optional=!(flags&8) && ((pos==3 && sign.size<=1) || !more() || !symbol.size || head.value!=symbol.data[0]);
        else if(f.version<=71)optional=!(flags&8) && pos==3 && sign.size<=1 && (!more() || !symbol.size || head.value!=symbol.data[0]);
        else if(f.version<120)optional=(!(flags&8) || (pos==3 && sign.size<=1)) && (!more() || !symbol.size || head.value!=symbol.data[0]);
        else{
            const bool has_input=more();
            const bool matches=has_input && symbol.size && head.value==symbol.data[0];
            optional=(!matches && (has_input && !(flags&8))) || (!matches && pos==3 && sign.size<=1);
        }
        if(!optional)for(Word i=0;i<symbol.size;++i){
            if(!more() || head.value!=symbol.data[i])return false;
            advance();
        }
        empty<Unit>(2);return true;
    }
    bool valid_groups(View<signed char> rules,View<unsigned char> seen){
        if(seen.size<=1)return true;
        if(!seen.data[seen.size-1])return false;
        Word index=0,remaining=seen.size;
        while(remaining){
            const int rule=index<rules.size?rules.data[index]:0;
            if(rule==127)break;
            const auto actual=seen.data[--remaining];
            if(remaining?actual!=rule:actual>rule)return false;
            if(index+1<rules.size && rules.data[index+1]>0)++index;
            if(f.version==60 && remaining)--remaining;
        }
        return true;
    }
    bool value(){
        const int fraction=scalar<int>(punct,f.version,7);
        const auto rules=get<signed char>(0,3);
        const int first=rules.size?rules.data[0]:0;
        const bool precise_fraction=f.version>=90;
        const bool use=f.version<=70?first>0:precise_fraction?rules.size!=0:static_cast<unsigned char>(first)<127;
        const Unit separator=use?scalar<Unit>(punct,f.version,2):0;
        const bool grouping=use && (f.version==60 || separator) && (!precise_fraction || static_cast<unsigned char>(first)<127);
        create<unsigned char>(4);
        unsigned group_size=0;Word groups_seen=0;
        Word n=view<Unit>(3).size;
        while(more()){
            if(digit(head.value)){resize<Unit>(3,++n,head.value);if(group_size<127)++group_size;}
            else if(grouping && group_size && head.value==separator){
                resize<unsigned char>(4,++groups_seen,static_cast<unsigned char>(group_size));group_size=0;
            }else break;
            advance();
        }
        if(groups_seen){
            resize<unsigned char>(4,groups_seen+1,static_cast<unsigned char>(group_size));
            if(!valid_groups(rules,view<unsigned char>(4)))return false;
        }
        int taken=0;
        const bool look=precise_fraction || more();
        const Unit point=look?scalar<Unit>(punct,f.version,1):0;
        if(look && (!precise_fraction || point) && more() && head.value==point){
            advance();
            while(more() && (!precise_fraction || taken<fraction) && digit(head.value)){
                if(taken<fraction){resize<Unit>(3,++n,head.value);++taken;}
                advance();
            }
            if(precise_fraction && taken<fraction)return false;
        }
        if(!n)return false;
        if(taken<fraction)resize<Unit>(3,n+static_cast<unsigned>(fraction-taken),f.version>=120?atoms[0]:static_cast<Unit>('0'));
        return true;
    }
    bool parse(){
        create<Unit>(3);
        if(f.version<=70 || f.version>=120)classification=money_character_type(f.version,f.kind,reinterpret_cast<void*>(f.ios));
        if(f.version>=120)money_widen(classification,money_atoms,money_atoms+sizeof(money_atoms),atoms);
        Pattern pattern{};
        reinterpret_cast<Pattern* (MEMBER *)(Punct*,Pattern*)>(punct->table[money_method(f.version,9)])(punct,&pattern);
        for(unsigned i=0;i<4;++i)switch(pattern.items[i]){
            case '$':if(!read_symbol(i))return false;break;
            case '+':read_sign();break;
            case 'v':if(!value())return false;break;
            case 'x':if(f.version>=70 && f.version<80)break;[[fallthrough]];
            case ' ':
                if(i==3)break;
                if(f.version>=71 && f.version<120)classification=money_character_type(f.version,f.kind,reinterpret_cast<void*>(f.ios));
                if(f.version>=120 && pattern.items[i]==' ' && (!more() || !space(head.value)))return false;
                while(more() && space(head.value))advance();
                break;
        }
        if(sign.size>1){
            for(Word i=1;i<sign.size;++i){
                if(!more() || head.value!=sign.data[i])return false;
                advance();
            }
            if(f.version<90 && !more())return false;
        }
        if(negative){
            const Word n=view<Unit>(3).size;resize<Unit>(3,n+1,0);
            auto data=const_cast<Unit*>(view<Unit>(3).data);
            for(Word i=n;i;--i)data[i]=data[i-1];data[0]=f.version>=120?atoms[10]:'-';
        }
        return true;
    }
    bool convert(View<Unit> digits){
        create<unsigned char>(5);resize<unsigned char>(5,digits.size,0);
        auto bytes=const_cast<unsigned char*>(view<unsigned char>(5).data);
        for(Word i=0;i<digits.size;++i){
            if(f.version>=120){
                if(i==0 && negative)bytes[i]='-';
                else bytes[i]=static_cast<unsigned char>('0'+digit_index(atoms,digits.data[i]));
            }else if(sizeof(Unit)==2 && f.version<=70)
                bytes[i]=static_cast<unsigned char>(reinterpret_cast<int (__cdecl *)(unsigned)>(money_narrow)(digits.data[i]));
            else bytes[i]=static_cast<unsigned char>(digits.data[i]);
        }
        const char* start=reinterpret_cast<const char*>(bytes);char* end=nullptr;int error=0;
        const unsigned row=f.version==60?0:f.version==70?1:f.version==71?2:f.version==80?3:4;
        double number;
        if(f.version<80){
            auto err=reinterpret_cast<int* (__cdecl *)()>(money_errno)();*err=0;
            number=reinterpret_cast<double (__cdecl *)(const char*,char**,int)>(money_parse[row])(start,&end,0);error=*err;
        }else number=reinterpret_cast<double (__cdecl *)(const char*,char**,int,int*)>(money_parse[row])(start,&end,0,&error);
        if(error || end==start)return false;
        *static_cast<double*>(f.target)=number;return true;
    }
    void apply(){
        bool ok=parse();
        if(!ok)resize<Unit>(3,0,0);
        const auto result=view<Unit>(3);
        if(f.mode==FieldResult)init<Unit>(f.target);
        else{
            if(!more())*f.state|=1;
            ok=ok && result.size;
            if(ok && f.mode==AmountResult)ok=convert(result);
            if(!ok){*f.state|=2;return;}
        }
        if(f.mode!=AmountResult)
            reinterpret_cast<void (MEMBER *)(void*,void*)>(routine<Unit>(Swap))(f.target,f.strings[3]);
    }
};
EXPORT void __cdecl read_money8(MoneyInput* f,Punct* p){MoneyReader<unsigned char>(*f,p).apply();}
EXPORT void __cdecl read_money16(MoneyInput* f,Punct* p){MoneyReader<Wide>(*f,p).apply();}
struct In2 {Word words[2];};
struct In3 {Word words[3];};
static __attribute__((noinline)) void get_money(unsigned ver,unsigned kind,void* first,void* last,bool intl,
                                               void* ios,int* state,void* out,InputMode mode){
    MoneyInput f;f.built=0;f.version=ver;f.kind=kind;f.ios=reinterpret_cast<Word>(ios);
    f.first=first;f.last=last;f.target=out;f.state=state;f.mode=mode;
    reinterpret_cast<Scope>(money_input_scope)(ver,kind,&f,ios,intl,nullptr);
}
#ifdef __i386__
#define MONEY_ITER_ARG(T) T
#define MONEY_ITER_COPY(it) (it)
#else
#define MONEY_ITER_ARG(T) const T*
#define MONEY_ITER_COPY(it) (*(it))
#endif
template<class It> static __attribute__((noinline)) It* read_iterator(unsigned ver,unsigned kind,It* result,
    const It& first,const It& last,bool intl,void* ios,int* state,void* value,InputMode mode){
    alignas(16) It head=first,tail=last;
    get_money(ver,kind,&head,&tail,intl,ios,state,value,mode);
    *result=head;return result;
}
#define GET_METHODS(V,K,It) \
    EXPORT void* MEMBER gfield##V##_##K(const void*,void* out,It* first,It* last,bool intl,void* ios){ \
        get_money(V,K,first,last,intl,ios,nullptr,out,FieldResult);return out;} \
    EXPORT It* MEMBER gstring##V##_##K(const void*,It* out,MONEY_ITER_ARG(It) first,MONEY_ITER_ARG(It) last,bool intl,void* ios,int* state,void* s){ \
        return read_iterator(V,K,out,MONEY_ITER_COPY(first),MONEY_ITER_COPY(last),intl,ios,state,s,StringResult);} \
    EXPORT It* MEMBER gamount##V##_##K(const void*,It* out,MONEY_ITER_ARG(It) first,MONEY_ITER_ARG(It) last,bool intl,void* ios,int* state,double* n){ \
        return read_iterator(V,K,out,MONEY_ITER_COPY(first),MONEY_ITER_COPY(last),intl,ios,state,n,AmountResult);}
#define THREE_GET(V,I) GET_METHODS(V,0,I) GET_METHODS(V,1,I) GET_METHODS(V,2,I)
GET_METHODS(60,0,In2) GET_METHODS(60,1,In2)
#ifdef __i386__
THREE_GET(70,In2) THREE_GET(71,In2)
#endif
THREE_GET(80,In3) THREE_GET(90,In2)
THREE_GET(120,In2) THREE_GET(140,In2)
