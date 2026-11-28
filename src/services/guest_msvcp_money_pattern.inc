// 國際格式旗標緊接在小數位數及兩個四欄格式之後，各字元型別的偏移相同。
namespace {
struct MoneyPattern { char field[4]; };
struct MoneyPunctuation {
    Word prefix[7];
    int digits;
    MoneyPattern positive,negative;
    unsigned char international;
};
static_assert(__builtin_offsetof(MoneyPunctuation,international)==7*sizeof(Word)+12);

// 先決定符號與數值的相對位置，再插入空欄或空白。VC7 的空白總是緊鄰貨幣符號，
// VC8 起的第一種間距緊鄰金額，第二種間距依正負號位置決定。
template<bool Modern>
MoneyPattern monetary_pattern(bool international,unsigned spacing,unsigned precedes,unsigned position){
    if(international || spacing>(Modern?2U:1U) || precedes>1 || position>4)
        return Modern?MoneyPattern{{'$','+','x','v'}}:MoneyPattern{{'$','+','v','x'}};
    const unsigned unsigned_symbol=precedes?0U:1U;
    const unsigned sign=position<=1?0U:position==2?2U:unsigned_symbol+(position==4);
    const unsigned symbol=unsigned_symbol+(sign<=unsigned_symbol);
    const unsigned value=3-symbol-sign;
    MoneyPattern ordered{{'v','v','v','x'}};
    ordered.field[sign]='+';
    ordered.field[symbol]='$';
    if(spacing){
        const unsigned gap=spacing==2?sign+(position!=2 && position!=4):
            Modern?value+(precedes==0):symbol+precedes;
        for(unsigned i=3;i>gap;--i)ordered.field[i]=ordered.field[i-1];
        ordered.field[gap]=spacing==2 && !position?'x':' ';
    }
    return ordered;
}
}
EXPORT void MEMBER money_pattern60(const MoneyPunctuation* self,MoneyPattern* out,
                                    unsigned char spacing,unsigned char precedes,unsigned char position){
    const bool fixed=self->international || spacing>1 || precedes>1 || position>4;
    const auto row=monetary_pattern<false>(fixed,spacing,precedes,0);
    // VC6 的符號位置是該列的位元組偏移。頭兩個格式相同，因此四欄會循環位移。
    const unsigned offset=fixed?0:position;
    MoneyPattern result{};
    for(unsigned i=0;i<4;++i)result.field[i]=row.field[(i+offset)%4];
    *out=result;
}
EXPORT void MEMBER money_pattern70(const MoneyPunctuation* self,MoneyPattern* out,unsigned spacing,unsigned precedes,unsigned position){
    *out=monetary_pattern<false>(self->international,spacing,precedes,position);
}
EXPORT void MEMBER money_pattern80(const MoneyPunctuation* self,MoneyPattern* out,unsigned spacing,unsigned precedes,unsigned position){
    *out=monetary_pattern<true>(self->international,spacing,precedes,position);
}

using PrepareMoney=MoneyPunctuation* (__cdecl *)(unsigned,unsigned,MoneyPunctuation*,unsigned char*,
    MoneyLocaleSource,const void*,bool,MoneyPunctuation**);
template<unsigned Version> __attribute__((noinline))
static void apply_money_formats(MoneyPunctuation* self,bool defaults,const unsigned char* flags){
    unsigned digits=flags[self->international?0:1];
    self->digits=digits<127?digits:0;
    if(defaults){
        self->positive=self->negative=MoneyPattern{{'$','+','x','v'}};
        return;
    }
    if constexpr(Version==60){
        money_pattern60(self,&self->positive,flags[3],flags[2],flags[6]);
        money_pattern60(self,&self->negative,flags[5],flags[4],flags[7]);
    }else{
        self->positive=monetary_pattern<(Version>=80)>(self->international,flags[3],flags[2],flags[6]);
        self->negative=monetary_pattern<(Version>=80)>(self->international,flags[5],flags[4],flags[7]);
    }
}
template<unsigned Version,unsigned Kind>
static void initialize_money_punct(MoneyPunctuation* self,bool defaults){
    unsigned char flags[8];
    reinterpret_cast<PrepareMoney>(prepare_money_punct)(Version,Kind,self,flags,MoneyLocaleSource::Active,
        nullptr,self->international!=0,nullptr);
    apply_money_formats<Version>(self,defaults,flags);
}
#define MP_INIT(V,K) EXPORT void MEMBER mpinit##V##_##K(MoneyPunctuation* self,const void*){initialize_money_punct<V,K>(self,false);}
#define MP_DEFAULT(K) EXPORT void MEMBER mpinit90_##K(MoneyPunctuation* self,const void*,bool defaults){initialize_money_punct<90,K>(self,defaults);}
MP_INIT(60,0) MP_INIT(60,1)
#ifdef __i386__
MP_INIT(70,0) MP_INIT(70,1) MP_INIT(70,2)
MP_INIT(71,0) MP_INIT(71,1) MP_INIT(71,2)
#endif
MP_INIT(80,0) MP_INIT(80,1) MP_INIT(80,2)
MP_DEFAULT(0) MP_DEFAULT(1) MP_DEFAULT(2)
#undef MP_INIT
#undef MP_DEFAULT
