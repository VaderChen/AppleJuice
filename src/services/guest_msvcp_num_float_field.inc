// _Getffld 的輸出供 CRT 進行第二階段轉換；舊 ABI 分別交回十進位或十六進位縮放量。
namespace {
static constexpr char decimal_alphabet[]="0123456789-+Ee";
static constexpr char hex_alphabet[]="0123456789ABCDEFabcdef-+XxPp";

struct FloatingInput:IntegerField {const unsigned* prepared{};};

struct FloatFieldText {
    char* next;
    unsigned limit,used{};
    long long scale{};
    bool seen{},discarded{};
    void digit(char c,bool fraction){
        seen=true;
        if(!fraction && !used && c=='0')return;
        if(used<limit){*next++=c;++used;}
        else{if(!fraction)++scale;discarded|=c!='0';}
    }
    void exponent(long long value,bool hex){
        value+=scale*(hex?4:1);
        const int bound=hex?4200:1100;
        const int n=value>bound?bound:value< -bound?-bound:static_cast<int>(value);
        if(!n)return;
        *next++=hex?'p':'e';
        if(n<0)*next++='-';
        char reversed[4];unsigned size=0;
        for(unsigned magnitude=n<0?-n:n;magnitude;magnitude/=10)
            reversed[size++]=static_cast<char>('0'+magnitude%10);
        while(size)*next++=reversed[--size];
    }
};

struct FloatCursor {
    void* first;
    void* last;
    unsigned value{};
    bool (*read)(FloatCursor&);
    void (*consume)(FloatCursor&);
    unsigned (*point)(FacetObject*,unsigned);
    unsigned (*separator)(FacetObject*,unsigned);
};
template<class Unit> struct TypedFloatCursor:FloatCursor {
    decltype(integer_stream<Unit>(0)) calls;
    TypedFloatCursor(IntegerField& f):FloatCursor{&integer_cursor<Unit>(f.begin,f.version),
            &integer_cursor<Unit>(f.end,f.version),0,refresh,advance,decimal,thousands},calls(integer_stream<Unit>(f.version)){}
    static bool refresh(FloatCursor& cursor){
        auto& self=static_cast<TypedFloatCursor&>(cursor);
        auto& first=*static_cast<TimeInput<Unit>*>(self.first);
        auto& last=*static_cast<TimeInput<Unit>*>(self.last);
        first.refresh_with(self.calls.peek);last.refresh_with(self.calls.peek);
        if(!first.buffer || last.buffer)return false;
        cursor.value=first.value;return true;
    }
    static void advance(FloatCursor& cursor){
        auto& self=static_cast<TypedFloatCursor&>(cursor);
        static_cast<TimeInput<Unit>*>(self.first)->advance_with(self.calls.take);
    }
    static unsigned decimal(FacetObject* punct,unsigned ver){return punctuation_unit<Unit>(punct,ver>=110?3:1,'.');}
    static unsigned thousands(FacetObject* punct,unsigned ver){return punctuation_unit<Unit>(punct,ver>=110?4:2,',');}
};

static __attribute__((noinline)) int collect_float_text(IntegerField& f,FacetObject* punct,const signed char* pattern,
        FieldSize length,unsigned char* window,FloatCursor& cursor,const unsigned* alphabet){
    const auto ver=f.version;
    const bool latest=ver==140,full=latest || f.flags;
    bool hex=!latest && f.flags;
    const char* src=full?hex_alphabet:decimal_alphabet;
    const auto more=[&]{return cursor.read(cursor);};
    const auto take=[&]{cursor.consume(cursor);};
    const auto sign=[&](char*& out){
        if(!more())return;
        const unsigned at=full?22:10;
        if(cursor.value==alphabet[at+1]){*out++='+';take();}
        else if(cursor.value==alphabet[at]){*out++='-';take();}
    };
    FloatFieldText text{f.output,latest && *f.hex_scale==1000000000?768U:36U};
    const bool grouping=length && (latest || (pattern[0]>0 && pattern[0]!=127));
    unsigned separator{};
    if(grouping)separator=cursor.separator(punct,ver);
    bool bad=false;
    const auto leading=[&]{
        if(latest && grouping)while(more() && cursor.value==separator){take();bad=true;}
    };
    leading();sign(text.next);
    if(latest)*text.next++='0';
    unsigned group_size=0;
    if((latest || hex) && more() && cursor.value==alphabet[0]){
        take();
        if(more() && (cursor.value==alphabet[24] || cursor.value==alphabet[25])){hex=true;take();}
        else{text.seen=true;group_size=latest;}
    }
    if(hex){if(!latest)*text.next++='0';*text.next++='x';}
    if(ver<=70 && more() && cursor.value==alphabet[0]){
        do{take();}while(more() && cursor.value==alphabet[0]);
        *text.next++='0';text.seen=true;
    }
    leading();
    if(!latest && length){
        FieldSize active=1;
        while(active<length && pattern[active-1]!=127 && pattern[active]>0)++active;
        length=active;
    }
    GroupWindow groups{pattern,window,length,length,0,0,0,0,ver};
    const unsigned digits=hex?22:10;
    const unsigned short* byte_masks=nullptr;
    bool masks_ready=false;
    const auto digit=[&](unsigned count)->char{
        if(ver<=70){
            const unsigned char c=static_cast<unsigned char>(f.kind && (ver==60 || f.kind==2)?
                time_current_wctob(cursor.value):cursor.value);
            if(ver==60 && !masks_ready){
                _lock_locales();
                const auto type=LookupCtype(60,0,f.locale);
                _unlock_locales();
                if(type==1)ThrowFieldBadCast();
                if(type)byte_masks=*reinterpret_cast<const unsigned short* const*>(type+2*sizeof(void*)+8);
                masks_ready=true;
            }
            if(byte_masks)return (byte_masks[c]&4)?static_cast<char>(c):0;
            return c>='0' && c<='9'?static_cast<char>(c):0;
        }
        for(unsigned i=0;i<count;++i)if(alphabet[i]==cursor.value)
            return hex && ver<=100 && i>=10 && i<16?static_cast<char>('a'+i-10):src[i];
        return 0;
    };
    while(more()){
        if(const auto c=digit(digits)){
            text.digit(c,false);
            if(group_size<127)++group_size;
        }else if(grouping && cursor.value==separator && (separator || latest)){
            if(group_size){groups.append(group_size);group_size=0;}
            else if(latest)bad=true;
            else break;
        }else break;
        take();
    }
    if(groups.count){if(group_size){groups.append(group_size);bad|=!groups.valid();}else bad=true;}
    if(ver>70 && text.seen && !text.used && (hex || !latest))*text.next++='0';
    char point=0;
    if(more() && cursor.value==cursor.point(punct,ver)){
        point=output_localeconv()->decimal_point[0];*text.next++=point;take();
    }
    if(!text.used){
        while(more() && cursor.value==alphabet[0]){take();text.seen=true;--text.scale;}
        if(text.scale<0 && !latest){*text.next++='0';++text.scale;}
    }
    while(more()){
        const auto c=digit(digits);if(!c)break;
        text.digit(c,true);take();
    }
    if(latest && text.discarded){
        char* last_digit=text.next-1;if(*last_digit==point)--last_digit;
        if(*last_digit=='0' || *last_digit==(hex?'8':'5'))++*last_digit;
    }
    long long exponent=0;
    const auto high=hex?26U:full?14U:12U,low=hex?27U:full?20U:13U;
    if(text.seen && more() && (cursor.value==alphabet[high] || cursor.value==alphabet[low])){
        take();text.seen=false;
        char exp_sign[1];char* end=exp_sign;sign(end);
        if(!latest){*text.next++=hex?'p':'e';if(end!=exp_sign)*text.next++=exp_sign[0];}
        while(more() && cursor.value==alphabet[0]){text.seen=true;take();}
        if(text.seen && !latest)*text.next++='0';
        unsigned stored=0;
        while(more()){
            const auto c=digit(hex && ver>=110 && !latest?22:10);
            if(!c)break;
            text.seen=true;
            if(latest){if(exponent<0x100000000000000LL)exponent=exponent*10+(c-'0');}
            else if(stored<8){*text.next++=c;++stored;}
            take();
        }
        if(end!=exp_sign && exp_sign[0]=='-')exponent=-exponent;
    }
    if(latest && text.seen)text.exponent(exponent,hex);
    if(!text.seen || bad)text.next=f.output;
    *text.next=0;
    if(hex && (!latest || text.seen))*f.hex_scale=latest?0:static_cast<int>(text.scale);
    return hex || latest?0:static_cast<int>(text.scale);
}

template<class Unit> static void float_alphabet(const IntegerField& f,unsigned* units){
    const auto ver=f.version;
    const bool latest=ver==140;
    const bool full=f.flags || latest;
    const char* src=full?hex_alphabet:decimal_alphabet;
    const unsigned chars=full?sizeof(hex_alphabet)-1:sizeof(decimal_alphabet)-1;
    Unit alphabet[sizeof(hex_alphabet)];
    if(ver>=110){
        _lock_locales();
        const auto type=LookupCtype(ver,f.kind,f.locale);
        _unlock_locales();
        if(type<=1)ThrowCtypeError(static_cast<unsigned>(type));
        auto ctype=reinterpret_cast<FacetObject*>(type);
        using Widen=const char* (MEMBER *)(FacetObject*,const char*,const char*,Unit*);
        reinterpret_cast<Widen>((*ctype)[sizeof(Unit)==1?7:11])(ctype,src,src+chars+latest,alphabet);
    }else{
        const auto* conversion=ver>=71 && f.kind==2?reinterpret_cast<const TimeConversion*>(
            static_cast<const unsigned char*>(f.self)+2*sizeof(void*)):nullptr;
        for(unsigned i=0;i<chars;++i)alphabet[i]=conversion?time_legacy_wide(*conversion,src[i]):
            sizeof(Unit)>1 && ver<=70?time_current_btowc(src[i]):static_cast<unsigned char>(src[i]);
    }
    for(unsigned i=0;i<chars;++i)units[i]=alphabet[i];
}
template<class Unit> static int parse_float_field(IntegerField& f,FacetObject* punct,
        const signed char* pattern,FieldSize length,unsigned char* window){
    const auto* alphabet=static_cast<FloatingInput&>(f).prepared;
    unsigned units[sizeof(hex_alphabet)];
    if(!alphabet){float_alphabet<Unit>(f,units);alphabet=units;}
    TypedFloatCursor<Unit> cursor(f);
    return collect_float_text(f,punct,pattern,length,window,cursor,alphabet);
}

}
EXPORT int __cdecl num_float_field(unsigned ver,unsigned kind,const void* self,char* out,
        void* begin,void* end,void* source,int* scale,bool force_hex){
    FloatingInput f;f.floating=true;f.version=ver;f.kind=kind;f.self=self;f.output=out;f.begin=begin;f.end=end;f.hex_scale=scale;
    const bool ios=ver>=100 || force_hex;
    const x64arm::msvcp_ios::Layout layout{sizeof(void*),ver};
    auto* base=static_cast<unsigned char*>(source);
    auto* loc=ios?*reinterpret_cast<FacetObject***>(base+layout.locale()):static_cast<FacetObject**>(source);
    f.locale=loc[ver==140];
    f.flags=force_hex || (ios && (*reinterpret_cast<unsigned*>(base+layout.flags())&0x3000)==0x3000);
    unsigned alphabet[sizeof(hex_alphabet)];
    if(ver==140){
        if(kind)float_alphabet<Wide>(f,alphabet);else float_alphabet<unsigned char>(f,alphabet);
        f.prepared=alphabet;
    }
    _lock_locales();const auto found=LookupFieldPunct(ver,kind,f.locale,true);_unlock_locales();
    if(found==1)ThrowFieldBadCast();
    auto punct=reinterpret_cast<FacetObject*>(found);
    if(punct && ver>70)return WithFieldGrouping(ver,kind,punct,&f);
    return kind?parse_float_field<Wide>(f,punct,nullptr,0,f.local_groups):
                parse_float_field<unsigned char>(f,punct,nullptr,0,f.local_groups);
}
