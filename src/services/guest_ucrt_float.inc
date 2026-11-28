// 純位元與迭代運算在客體內執行。超越函數及浮點例外交給現有 CRT 服務。
namespace ucrt_primitives {
enum Slot {
#define UCRT_MATH(name) slot_##name,
#include "ucrt_float_bindings.inc"
#undef UCRT_MATH
    slots
};
EXPORT __attribute__((section(".rdata"))) const volatile __UINTPTR_TYPE__ ucrt_float_services[slots]{};

template<class T> T unary(Slot slot,T value){
    return reinterpret_cast<T (__cdecl *)(T)>(ucrt_float_services[slot])(value);
}
static void raise(int flags){
    reinterpret_cast<int (__cdecl *)(int)>(ucrt_float_services[slot_feraiseexcept])(flags);
}
template<class T,class U> struct Primitive {
    using Parts=FloatParts<U>;
    static constexpr U infinity=U(Parts::max_exponent)<<Parts::fraction_bits;
    static constexpr U nan=infinity|(Parts::leading>>1);
    static U bits(T x){return __builtin_bit_cast(U,x);}
    static T number(U value){return __builtin_bit_cast(T,value);}
    static T polynomial(T x,const T* table,int degree){
#pragma clang fp contract(off)
        T result=*table;
        for(int i=0;i<degree;++i)result=result*x+*++table;
        return result;
    }
    static T logarithm(T x,int base){
        U raw=bits(x), magnitude=raw&~Parts::sign_bit;
        if(magnitude>infinity)return x;
        if(!magnitude){raise(8);return number(infinity|Parts::sign_bit);}
        if(raw&Parts::sign_bit){raise(16);return number(nan);}
        if(magnitude==infinity)return x;
        Slot slot=sizeof(T)==4?(base<0?slot_log2f:base?slot_log10f:slot_logf):
                                (base<0?slot_log2:base?slot_log10:slot_log);
        return unary<T>(slot,x);
    }
    static T sine(T x,unsigned quadrant){
        U magnitude=bits(x)&~Parts::sign_bit;
        if(magnitude>infinity)return x;
        if(magnitude==infinity){raise(16);return number(nan);}
        bool cosine=(quadrant&1)!=0;
        Slot slot=sizeof(T)==4?(cosine?slot_cosf:slot_sinf):(cosine?slot_cos:slot_sin);
        T result=magnitude?unary<T>(slot,x):(cosine?T(1):x);
        return quadrant&2?number(bits(result)^Parts::sign_bit):result;
    }
    static short exponential(T* value,T multiplier,int power){
        T x=*value;
        U raw=bits(x),y=bits(multiplier),abs_x=raw&~Parts::sign_bit,abs_y=y&~Parts::sign_bit;
        if(abs_x>infinity)return 2;
        if(abs_y>infinity){*value=multiplier;return 2;}
        if((raw==infinity && !abs_y) || (raw==(infinity|Parts::sign_bit) && abs_y==infinity)){
            raise(16);*value=number(nan);return 2;
        }
        if(!abs_y || abs_y==infinity){*value=multiplier;return abs_y?1:0;}
        const T limit=sizeof(T)==4?T(229):T(1842);
        if(x < -limit){*value=number(y&Parts::sign_bit);return 0;}
        if(x > limit){
            *value=number((y&Parts::sign_bit)|infinity);
            if(abs_x!=infinity)raise(4);
            return 1;
        }
        // 先把 e^x 分解為小範圍指數及二次冪，讓額外的冪次能抵銷中間溢位。
        double scaled=double(x)*0x1.71547652b82fep+0;
        int exponent=static_cast<int>(scaled+(scaled<0?-0.5:0.5));
        double remainder=(double(x)-exponent*0x1.62e42fee00000p-1)-exponent*0x1.a39ef35793c76p-33;
        if(abs_x)y=bits(T(multiplier*unary<double>(slot_exp,remainder)));
        // UCRT 的累加器遵循 Windows 32 位元 long。
        int final_power=static_cast<int>(static_cast<unsigned>(power)+static_cast<unsigned>(exponent));
        short code=Parts{y}.scale(&y,final_power);
        *value=number(y);
        if(code==0 || code==1)raise(code==0?2:4);
        return code;
    }
};
#define PRECISION(width,T,U) \
    EXPORT short ucrt_int##width(U* value,short power){return FloatParts<U>{*value}.truncate(value,power,false);} \
    EXPORT T ucrt_poly##width(T x,const T* table,int n){return Primitive<T,U>::polynomial(x,table,n);} \
    EXPORT T ucrt_log##width(T x,int base){return Primitive<T,U>::logarithm(x,base);} \
    EXPORT T ucrt_sin##width(T x,unsigned quadrant){return Primitive<T,U>::sine(x,quadrant);} \
    EXPORT short ucrt_exp##width(T* x,T y,int power){return Primitive<T,U>::exponential(x,y,power);}
PRECISION(32,float,unsigned)
PRECISION(64,double,unsigned long long)
#undef PRECISION
}
