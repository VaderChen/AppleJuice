#define EXPORT extern "C" __declspec(dllexport)
#include "guest_d2d1_math.inc"
#ifdef __i386__
#include "guest_crt_port_io.inc"
#endif
// 直接處理 IEEE 位元，讓客體的 DAZ 或 FTZ 設定不影響次正規數。
template<class UInt> struct FloatParts {
    static constexpr int fraction_bits=sizeof(UInt)==4?23:52;
    static constexpr int max_exponent=sizeof(UInt)==4?255:2047;
    static constexpr int bias=max_exponent/2;
    static constexpr UInt leading=UInt{1}<<fraction_bits;
    static constexpr UInt fraction_mask=leading-1;
    static constexpr UInt sign_bit=UInt{1}<<(sizeof(UInt)*8-1);

    UInt bits;
    UInt sign() const {return bits & sign_bit;}
    UInt fraction() const {return bits & fraction_mask;}
    int exponent() const {return static_cast<int>((bits>>fraction_bits)&max_exponent);}
    short special_code() const {return fraction()?2:1;}

    // 次正規數左移出隱藏位之後，回傳與一般 IEEE 指數欄相同尺度的指數。
    int normalize_fraction(UInt& field) const {
        if(!field)return 1;
        const int zeros=sizeof(UInt)==4?__builtin_clz(static_cast<unsigned>(field)):
            __builtin_clzll(static_cast<unsigned long long>(field));
        const int shift=zeros-(sizeof(UInt)*8-1-fraction_bits);
        field=(field<<shift)&fraction_mask;
        return 1-shift;
    }
    short normalize(UInt* dst) const {
        UInt field=fraction();
        const int exp=normalize_fraction(field);
        *dst=sign()|field;
        return static_cast<short>(exp);
    }
    short unscale(short* power,UInt* dst) const {
        int exp=exponent();
        if(exp==max_exponent){*power=0;return special_code();}
        UInt field=fraction();
        if(!exp){
            if(!field){*power=0;return 0;}
            exp=normalize_fraction(field);
        }
        *dst=sign()|(UInt(bias-1)<<fraction_bits)|field;
        *power=static_cast<short>(exp-(bias-1));
        return -1;
    }
    short scale(UInt* dst,int power) const {
        int exp=exponent();
        if(exp==max_exponent)return special_code();
        UInt field=fraction();
        if(!exp){
            if(!field)return 0;
            exp=normalize_fraction(field);
        }
        if(power>=max_exponent-exp){*dst=sign()|(UInt(max_exponent)<<fraction_bits);return 1;}
        if(power> -exp){*dst=sign()|(UInt(exp+power)<<fraction_bits)|field;return -1;}
        if(power< -fraction_bits-exp){*dst=sign();return 0;}

        // 捨去低位時使用最接近值，正中間取偶數；進位可形成最小正規數。
        const int shift=1-exp-power;
        const UInt significand=leading|field;
        const UInt half=UInt{1}<<(shift-1);
        const UInt discarded=significand&((half-1)|half);
        UInt rounded=significand>>shift;
        if(discarded>half || (discarded==half && (rounded&1)))++rounded;
        *dst=sign()|rounded;
        return rounded?-1:0;
    }
    short truncate(UInt* dst,short power,bool legacy=true) const {
        const int exp=exponent();
        if(exp==max_exponent)return special_code();
        if(!(bits & ~sign_bit))return 0;
        // 舊 CRT 的位數計算以有號 16 位元暫存。
        const int full_drop=bias+fraction_bits-exp-power;
        const int drop=legacy?static_cast<short>(full_drop):full_drop;
        if(drop<=0)return 0;
        const UInt kept=drop>fraction_bits?sign():bits&~((UInt{1}<<drop)-1);
        if(kept==bits)return 0;
        *dst=kept;
        return -1;
    }
};
#define FLOAT_PARTS(width,type) \
    EXPORT short normalize##width(type* value){return FloatParts<type>{*value}.normalize(value);} \
    EXPORT short unscale##width(short* power,type* value){return FloatParts<type>{*value}.unscale(power,value);} \
    EXPORT short scale##width(type* value,int power){return FloatParts<type>{*value}.scale(value,power);} \
    EXPORT short truncate##width(type* value,short power){return FloatParts<type>{*value}.truncate(value,power);}
FLOAT_PARTS(32,unsigned)
FLOAT_PARTS(64,unsigned long long)
#undef FLOAT_PARTS

// Windows 的浮點值採小端序，這些入口回傳可寫入的原始字組地址。
EXPORT unsigned short* low_word(unsigned short* words){return words;}
EXPORT unsigned short* high_word32(unsigned short* words){return words+1;}
EXPORT unsigned short* high_word64(unsigned short* words){return words+3;}

#include "guest_msvcp_sto_fields.inc"

#include "msvcp_special_polynomials.hpp"

// 兩種精度共用遞迴，x86 stdcall 由客體常式清理參數並以 ST(0) 傳回。
#define SMF_POLY(name, parameters, arguments) \
    EXPORT double __stdcall smf_##name parameters(double){return x64arm::special_math::name arguments;} \
    EXPORT float __stdcall smf_##name##f parameters(float){return static_cast<float>(x64arm::special_math::name arguments);}
#define SMF_NX(type) (unsigned n,type x)
#define SMF_NMX(type) (unsigned n,unsigned m,type x)
SMF_POLY(legendre,SMF_NX,(n,x))
SMF_POLY(hermite,SMF_NX,(n,x))
SMF_POLY(laguerre,SMF_NX,(n,x))
SMF_POLY(assoc_legendre,SMF_NMX,(n,m,x))
SMF_POLY(assoc_laguerre,SMF_NMX,(n,m,x))
#undef SMF_NMX
#undef SMF_NX
#undef SMF_POLY

#include "guest_ucrt_float.inc"
#include "guest_msvcp_xprec.inc"

#if defined(__i386__)
#include "crt_control_word.hpp"
// 每個輸出指標同時選擇對應的單元。依 ABI 次序寫回，兩指標也可以相同。
EXPORT int crt_control87_2(unsigned requested,unsigned mask,unsigned* x87,unsigned* sse){
    using namespace x64arm::crt_control_word;
    if(x87){
        unsigned short raw;
        __asm__ volatile("fstcw %0":"=m"(raw));
        const unsigned short updated=update_x87(raw,requested,mask);
        if(updated!=raw)__asm__ volatile("fldcw %1\n\tfstcw %0":"=m"(raw):"m"(updated));
        *x87=x87_word(raw);
    }
    if(sse){
        unsigned raw;
        __asm__ volatile("stmxcsr %0":"=m"(raw));
        const unsigned updated=update_sse(raw,requested,mask,true);
        if(updated!=raw)__asm__ volatile("ldmxcsr %1\n\tstmxcsr %0":"=m"(raw):"m"(updated));
        *sse=sse_word(raw);
    }
    return 1;
}
#endif
