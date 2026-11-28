// MSVC 的 _MP_arr 有五個 64 位元槽，四個 32 位元數位由低到高保存乘積。
namespace {
using MpWord=unsigned long long;
using MpDigit=unsigned;
static MpWord mp_pair(const MpWord* digits){return digits[0]+(digits[1]<<32);}
static void mp_store(MpWord* digits,MpWord low,MpWord high){
    digits[0]=MpDigit(low);
    digits[1]=low>>32;
    digits[2]=MpDigit(high);
    digits[3]=high>>32;
    digits[4]=0;
}
}
EXPORT MpWord mp_get(const MpWord* digits){return mp_pair(digits);}
EXPORT void mp_add(MpWord* digits,MpWord addend){
    const auto low=mp_pair(digits)+addend;
    mp_store(digits,low,mp_pair(digits+2)+(low<addend));
}
// 舊 CRT 在進位消失時停止寫入，保留後續數位與工作槽。
EXPORT void mp_add_legacy(MpWord* digits,MpWord addend){
    for(unsigned i=0;i<5 && (i<2 || addend);++i){
        const auto sum=digits[i]+MpDigit(addend);
        digits[i]=MpDigit(sum);
        addend=(addend>>32)+(sum>>32);
    }
}
EXPORT void mp_mul(MpWord* digits,MpWord a,MpWord b){
#ifdef __x86_64__
    const auto product=static_cast<unsigned __int128>(a)*b;
    mp_store(digits,MpWord(product),MpWord(product>>64));
#else
    const MpWord a0=MpDigit(a),a1=a>>32,b0=MpDigit(b),b1=b>>32;
    const MpWord low=a0*b0,cross1=a1*b0+(low>>32),cross2=a0*b1+MpDigit(cross1);
    mp_store(digits,(cross2<<32)|MpDigit(low),a1*b1+(cross1>>32)+(cross2>>32));
#endif
}
EXPORT void mp_rem(MpWord* digits,MpWord divisor){
    MpWord remainder=0;
#ifdef __x86_64__
    const auto low=mp_pair(digits);
    const auto upper=mp_pair(digits+2)%divisor;
    MpWord quotient;
    // 先約減被除數高半部，使第二次 128 ÷ 64 的商可放進 RAX。
    __asm__("divq %4":"=a"(quotient),"=d"(remainder):"a"(low),"d"(upper),"r"(divisor):"cc");
#else
    if(divisor<=0xffffffffULL){
        MpDigit part=0;
        for(unsigned i=4;i;--i){
            MpDigit quotient;
            __asm__("divl %4":"=a"(quotient),"=d"(part):"a"(MpDigit(digits[i-1])),"d"(part),"r"(MpDigit(divisor)):"cc");
        }
        remainder=part;
    }else{
        // Win32 沒有 128 ÷ 64 指令。每帶入一個位元時，保留第 65 位的進位再約減。
        for(unsigned i=4;i;--i){
            MpDigit digit=MpDigit(digits[i-1]);
            for(unsigned bit=0;bit<32;++bit,digit<<=1){
                const bool carry=(remainder>>63)!=0;
                remainder=(remainder<<1)|(digit>>31);
                if(carry || remainder>=divisor)remainder-=divisor;
            }
        }
    }
#endif
    mp_store(digits,remainder,0);
}
