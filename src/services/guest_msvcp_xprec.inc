#include "msvcp_xprec_ops.h"

namespace stl_expansion {
EXPORT __attribute__((section(".rdata"))) const volatile __UINTPTR_TYPE__ xp_exact_service[1]{};

template<class T,class U> struct Words {
    using F=ucrt_primitives::Primitive<T,U>;
    using Parts=FloatParts<U>;
    static constexpr int precision=Parts::fraction_bits+1,half=precision/2;
    static constexpr U sign=Parts::sign_bit;
    static U magnitude(T value){return F::bits(value)&~sign;}
    static bool single(const T* value,int n){return n==1 || !magnitude(value[0]) || magnitude(value[0])>=F::infinity || !magnitude(value[1]);}
    static int top(U m){
        if constexpr(sizeof(U)==4)return 31-__builtin_clz(m);
        else return 63-__builtin_clzll(m);
    }
    // 將整數乘二的冪直接編成 IEEE 格式。可精確保存次正規數與負號。
    static T encode(U m,int power,U negative){
        const int high=top(m),exponent=high+power;
        if(exponent<1-Parts::bias)return F::number(negative|(m<<(power+Parts::bias+precision-2)));
        const U fraction=(m<<(Parts::fraction_bits-high))&Parts::fraction_mask;
        return F::number(negative|(U(exponent+Parts::bias)<<Parts::fraction_bits)|fraction);
    }
    static T* unpack(T* p,int n,U m,int power,U negative){
        for(int i=0;i<n;++i){
            if(!m){p[i]=T(0);break;}
            const int spare=top(m)+1-(i==n-1?precision:half);
            U tail=spare>0?m&((U(1)<<spare)-1):0;
            const int shift=spare>0?spare:0;
            p[i]=encode(m>>shift,power+shift,negative);
            m=tail;
        }
        return p;
    }
    static T* set(T* p,int n,T value){
        if(n<=0)return p;
        const U raw=F::bits(value),mag=raw&~sign;
        if(n==1 || !mag || mag>=F::infinity){
            p[0]=value;
            if(n>1 && mag>=F::infinity)p[1]=T(0);
            return p;
        }
        const Parts parts{raw};
        const int e=parts.exponent();
        return unpack(p,n,parts.fraction()|(e?Parts::leading:0),(e?e:1)-Parts::bias-Parts::fraction_bits,raw&sign);
    }
    static T* integer(T* p,int n,int value){
        if(n<=0)return p;
        if(n==1 || !value){p[0]=static_cast<T>(value);return p;}
        const auto mag=value<0?0U-static_cast<unsigned>(value):static_cast<unsigned>(value);
        return unpack(p,n,U(mag),0,value<0?sign:0);
    }
    static void exact(StlExpansionOp op,const T* a,int n,const T* b,int m,T* out,int count){
        using Service=unsigned (__cdecl *)(StlExpansionOp,unsigned,const T*,int,const T*,int,T*,int);
        const auto flags=reinterpret_cast<Service>(xp_exact_service[0])(op,sizeof(T)*8,a,n,b,m,out,count);
        if(flags)ucrt_primitives::raise(flags);
    }
    static T get(const T* p,int n){
        if(n<=0)return T(0);
        if(single(p,n))return p[0];
        if(n==2 || !magnitude(p[2]))return p[0]+p[1];
        T result;
        exact(StlExpansionOp::Round,p,n,nullptr,0,&result,1);
        return result;
    }
    static T* move(T* p,int n,const T* q){
        if(p==q || n<=0)return p;
        if(reinterpret_cast<__UINTPTR_TYPE__>(p)<reinterpret_cast<__UINTPTR_TYPE__>(q)){
            for(int i=0;i<n;++i)p[i]=q[i];
        }else for(int i=n;i>0;--i)p[i-1]=q[i-1];
        return p;
    }
    static T* scale(T* p,int n,int exponent){
        for(int i=0;i<n;++i){
            U raw=F::bits(p[i]);const U before=raw&~sign;
            if(!before)break;
            const auto classification=Parts{raw}.scale(&raw,exponent);
            p[i]=F::number(raw);
            if(before<F::infinity && (classification==0 || classification==1)){
                reinterpret_cast<int (__cdecl *)(int)>(sto_field::sto_field_services[4])(34);
                ucrt_primitives::raise(classification==1?5:3);
            }
            if(!classification)break;
        }
        return p;
    }
    static bool short_word(T value){
        U raw=magnitude(value);const Parts parts{raw};
        if(!raw || raw>=F::infinity)return false;
        U m=parts.fraction()|(parts.exponent()?Parts::leading:0);
        const int drop=top(m)+1-half;
        return drop<=0 || !(m&((U(1)<<drop)-1));
    }
    static bool power_of_two(T value,int& power){
        const Parts parts{magnitude(value)};
        const int exp=parts.exponent();const U fraction=parts.fraction();
        if(exp){power=exp-Parts::bias;return exp!=Parts::max_exponent && !fraction;}
        if(!fraction || (fraction&(fraction-1)))return false;
        power=top(fraction)+1-Parts::bias-Parts::fraction_bits;
        return true;
    }
    static T* binary(StlExpansionOp op,T* p,int n,const T* q,int m){
        if(n<=0 || m<=0)return p;
        T a=p[0],b=q[0];
        const bool multiply=op==StlExpansionOp::Multiply;
        if(op==StlExpansionOp::Subtract)b=-b;
        if(!multiply && !magnitude(b))return p;
        const bool scalar_a=single(p,n),scalar_b=single(q,m);
        if(magnitude(a)>=F::infinity || magnitude(b)>=F::infinity ||
           (multiply && (!magnitude(a) || !magnitude(b)))){
            return set(p,n,multiply?a*b:a+b);
        }
        if(!multiply && scalar_b && a==-b){
            for(int i=1;i<n;++i){p[i-1]=p[i];if(!magnitude(p[i-1]))return p;}
            p[n-1]=T(0);return p;
        }
        int power;
        if(multiply && scalar_b && power_of_two(b,power)){
            if(F::bits(b)&sign)for(int i=0;i<n && magnitude(p[i]);++i)p[i]=-p[i];
            return scale(p,n,power);
        }
        if(scalar_a && scalar_b){
            const T result=multiply?a*b:a+b;
            if(n==1 || magnitude(result)>=F::infinity)return set(p,n,result);
            if(multiply && short_word(a) && short_word(b))return set(p,n,result);
            if(!multiply){
                // 兩個有限字相加，用捨入誤差判定結果是否可由一個完整浮點值保存。
                const T large=magnitude(a)>=magnitude(b)?a:b;
                const T small=magnitude(a)>=magnitude(b)?b:a;
                if((result-large)==small)return set(p,n,result);
                if(result==large && short_word(large)){
                    p[0]=large;
                    set(p+1,n-1,small);
                    return p;
                }
            }
        }
        exact(op,p,n,q,m,p,n);
        return p;
    }
    static T* root(T* p,int n,bool reciprocal){
        if(n<=0)return p;
        const T a=p[0];const U raw=F::bits(a),mag=raw&~sign;
        if(mag>F::infinity)return p;
        if(reciprocal){
            if(!mag || mag==F::infinity)return set(p,n,!mag?F::number(F::infinity):T(0));
            if(n==1)return set(p,n,T(1)/a);
        }else{
            if(!mag)return p;
            if(raw&sign){ucrt_primitives::raise(16);return set(p,n,F::number(F::nan));}
            if(mag==F::infinity)return p;
            if(n==1){
                if constexpr(sizeof(T)==4)p[0]=__builtin_sqrtf(a);
                else p[0]=__builtin_sqrt(a);
                return p;
            }
        }
        int power;
        if(single(p,n) && power_of_two(a,power) && (reciprocal || power%2==0)){
            set(p,n,(raw&sign)?T(-1):T(1));
            return scale(p,n,reciprocal?-power:power/2);
        }
        exact(reciprocal?StlExpansionOp::Reciprocal:StlExpansionOp::SquareRoot,p,n,nullptr,0,p,n);
        return p;
    }
    static T decimal(T* p,int power,int* error){
        if(!power || !magnitude(p[0]))return get(p,4);
        if(magnitude(p[0])<F::infinity){
            if(power>=1 && power<=4){
                const T factors[]{T(10),T(100),T(1000),T(10000)};
                binary(StlExpansionOp::Multiply,p,4,&factors[power-1],1);
            }else exact(StlExpansionOp::DecimalScale,p,4,nullptr,power,p,4);
        }
        const T value=get(p,4);
        if(!magnitude(value) || magnitude(value)==F::infinity){
            reinterpret_cast<int (__cdecl *)(int)>(sto_field::sto_field_services[4])(34);
            if(error)*error|=1;
        }
        return value;
    }
};
}

// Windows long double 與 double 的函式共用 binary64 入口。
#define XP_FUNCTIONS(W,T,U) \
    using Xp##W=stl_expansion::Words<T,U>; \
    EXPORT T xp##W##_getw(const T* p,int n){return Xp##W::get(p,n);} \
    EXPORT T* xp##W##_setw(T* p,int n,T x){return Xp##W::set(p,n,x);} \
    EXPORT T* xp##W##_setn(T* p,int n,int x){return Xp##W::integer(p,n,x);} \
    EXPORT T* xp##W##_movx(T* p,int n,const T* q){return Xp##W::move(p,n,q);} \
    EXPORT T* xp##W##_ldexpx(T* p,int n,int e){return Xp##W::scale(p,n,e);} \
    EXPORT T* xp##W##_addh(T* p,int n,T x){return Xp##W::binary(StlExpansionOp::Add,p,n,&x,1);} \
    EXPORT T* xp##W##_mulh(T* p,int n,T x){return Xp##W::binary(StlExpansionOp::Multiply,p,n,&x,1);} \
    EXPORT T* xp##W##_addx(T* p,int n,const T* q,int m){return Xp##W::binary(StlExpansionOp::Add,p,n,q,m);} \
    EXPORT T* xp##W##_subx(T* p,int n,const T* q,int m){return Xp##W::binary(StlExpansionOp::Subtract,p,n,q,m);} \
    EXPORT T* xp##W##_mulx(T* p,int n,const T* q,int m,T*){return Xp##W::binary(StlExpansionOp::Multiply,p,n,q,m);} \
    EXPORT T* xp##W##_invx(T* p,int n,T*){return Xp##W::root(p,n,true);} \
    EXPORT T* xp##W##_sqrtx(T* p,int n,T*){return Xp##W::root(p,n,false);} \
    EXPORT T xp##W##_decimal(T* p,int power,int* error){return Xp##W::decimal(p,power,error);} \
    EXPORT T xp##W##_scalar_decimal(T x,int power,int* error){T p[4];Xp##W::set(p,4,x);return Xp##W::decimal(p,power,error);}
XP_FUNCTIONS(32,float,unsigned)
XP_FUNCTIONS(64,double,unsigned long long)
#undef XP_FUNCTIONS
