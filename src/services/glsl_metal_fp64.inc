// Metal 的整數指令承接 binary64。值與緩衝區都使用原始 IEEE 754 位元。
constexpr const char* gl_msl_fp64_source=R"msl(
#ifdef __METAL_VERSION__
#define X64ARM_FP64_CONSTANT constant constexpr
namespace x64arm_fp64 {
using u64 = ulong;
using u32 = uint;
static inline int leading(u64 x){return int(metal::clz(x));}
#else
#define X64ARM_FP64_CONSTANT constexpr
namespace x64arm_fp64 {
using u64 = std::uint64_t;
using u32 = std::uint32_t;
static inline int leading(u64 x){return std::countl_zero(x);}
#endif

X64ARM_FP64_CONSTANT u64 sign_bit=1ul<<63, hidden_bit=1ul<<52, fraction=hidden_bit-1;
X64ARM_FP64_CONSTANT u64 infinity=0x7fful<<52, quiet_bit=hidden_bit>>1, quiet_nan=infinity|quiet_bit;
#undef X64ARM_FP64_CONSTANT

static inline bool nan(u64 x){return (x&~sign_bit)>infinity;}
static inline bool infinite(u64 x){return (x&~sign_bit)==infinity;}
static inline bool zero(u64 x){return (x&~sign_bit)==0;}
static inline u64 propagate_nan(u64 a,u64 b){
    return (nan(a)?a:b)|quiet_bit;
}
static inline u64 shift_right_jam(u64 value,int distance){
    if(distance<=0)return value;
    if(distance>=64)return value!=0;
    return (value>>distance)|u64((value<<(64-distance))!=0);
}

struct Finite {u64 significand;int exponent;};

static inline Finite unpack(u64 value){
    const int exponent=int((value>>52)&0x7fful);
    return {(value&fraction)|(exponent?hidden_bit:0),exponent?exponent-1023:-1022};
}
static inline Finite normalized(u64 value){
    auto result=unpack(value);
    const int shift=leading(result.significand)-11;
    result.significand<<=shift;
    result.exponent-=shift;
    return result;
}

// 尾端三位保留 guard、round 與 sticky，最後採最接近偶數。
static inline u64 pack(u64 sign,int exponent,u64 significand){
    if(exponent < -1022){
        significand=shift_right_jam(significand,-1022-exponent);
        exponent=-1022;
    }
    const u64 tail=significand&7ul;
    significand=(significand>>3)+u64(tail>4 || (tail==4 && (significand&8ul)));
    if(significand>=hidden_bit*2){significand>>=1;++exponent;}
    if(exponent>1023)return sign|infinity;
    const u64 biased=significand>=hidden_bit?u64(exponent+1023):0;
    return sign|(biased<<52)|(significand&fraction);
}

static inline u64 add(u64 a,u64 b){
    if(nan(a) || nan(b))return propagate_nan(a,b);
    if(infinite(a) || infinite(b)){
        if(infinite(a) && infinite(b) && ((a^b)&sign_bit))return quiet_nan;
        return infinite(a)?a:b;
    }
    if((a&~sign_bit)<(b&~sign_bit)){const u64 temp=a;a=b;b=temp;}
    if(zero(b))return zero(a)?a&b:a;
    const auto left=unpack(a),right=unpack(b);
    const u64 sign=a&sign_bit;
    int exponent=left.exponent;
    const u64 large=left.significand<<3;
    const u64 small=shift_right_jam(right.significand<<3,exponent-right.exponent);
    if((a^b)&sign_bit){
        const u64 difference=large-small;
        if(!difference)return 0;
        const int shift=leading(difference)-8;
        return pack(sign,exponent-shift,difference<<shift);
    }
    u64 sum=large+small;
    if(sum>=(hidden_bit<<4)){sum=shift_right_jam(sum,1);++exponent;}
    return pack(sign,exponent,sum);
}

static inline u64 sub(u64 a,u64 b){return add(a,b^sign_bit);}

struct Product {u64 high,low;};

static inline Product shift_left(Product value,int distance){
    if(!distance)return value;
    if(distance>=64)return {value.low<<(distance-64),0};
    return {(value.high<<distance)|(value.low>>(64-distance)),value.low<<distance};
}
static inline Product shift_right_jam(Product value,int distance){
    if(!distance)return value;
    if(distance>=128)return {0,u64(value.high || value.low)};
    if(distance>=64)return {0,shift_right_jam(value.high,distance-64)|u64(value.low!=0)};
    return {value.high>>distance,(value.high<<(64-distance))|(value.low>>distance)|
        u64((value.low<<(64-distance))!=0)};
}
static inline bool less(Product a,Product b){
    return a.high<b.high || (a.high==b.high && a.low<b.low);
}

static inline Product multiply_bits(u64 a,u64 b){
    constexpr u64 mask=0xfffffffful;
    const u64 a_low=a&mask,a_high=a>>32,b_low=b&mask,b_high=b>>32;
    const u64 low=a_low*b_low;
    const u64 middle=a_high*b_low+(low>>32);
    const u64 carry=a_low*b_high+(middle&mask);
    return {a_high*b_high+(middle>>32)+(carry>>32),(carry<<32)|(low&mask)};
}

static inline u64 mul(u64 a,u64 b){
    if(nan(a) || nan(b))return propagate_nan(a,b);
    const u64 sign=(a^b)&sign_bit;
    if(infinite(a) || infinite(b))return zero(a) || zero(b)?quiet_nan:sign|infinity;
    if(zero(a) || zero(b))return sign;
    const auto left=normalized(a),right=normalized(b);
    const auto product=multiply_bits(left.significand,right.significand);
    const int extra=int(product.high>>41);
    const int shift=49+extra;
    const u64 significand=(product.high<<(64-shift))|(product.low>>shift)|
                          u64((product.low<<(64-shift))!=0);
    return pack(sign,left.exponent+right.exponent+extra,significand);
}

static inline u64 fma(u64 a,u64 b,u64 c){
    if(nan(a) || nan(b))return propagate_nan(a,b);
    if(nan(c))return c|quiet_bit;
    u64 sign=(a^b)&sign_bit;
    const u64 addend_sign=c&sign_bit;
    if(infinite(a) || infinite(b)){
        if(zero(a) || zero(b) || (infinite(c) && sign!=addend_sign))return quiet_nan;
        return sign|infinity;
    }
    if(infinite(c))return c;
    if(zero(a) || zero(b))return add(sign,c);
    if(zero(c))return mul(a,b);
    const auto left=normalized(a),right=normalized(b),addend=normalized(c);
    auto product=multiply_bits(left.significand,right.significand);
    const int extra=int(product.high>>41);
    int exponent=left.exponent+right.exponent+extra,other_exponent=addend.exponent;
    // 以位元 125 為最高有效位，保留完整 106 位元乘積做相加，再依最接近偶數捨入一次。
    product=shift_left(product,21-extra);
    Product other{addend.significand<<9,0};
    const bool subtract=sign!=addend_sign;
    if(exponent<other_exponent || (exponent==other_exponent && less(product,other))){
        const auto temp=product;product=other;other=temp;
        const auto exp=exponent;exponent=other_exponent;other_exponent=exp;
        sign=addend_sign;
    }
    other=shift_right_jam(other,exponent-other_exponent);
    if(subtract){
        product={product.high-other.high-u64(product.low<other.low),product.low-other.low};
        if(!product.high && !product.low)return 0;
        const int shift=product.high?leading(product.high)-2:leading(product.low)+62;
        product=shift_left(product,shift);
        exponent-=shift;
    }else{
        const u64 low=product.low+other.low;
        product={product.high+other.high+u64(low<product.low),low};
        if(product.high&(1ul<<62)){product=shift_right_jam(product,1);++exponent;}
    }
    return pack(sign,exponent,shift_right_jam(product,70).low);
}

static inline u64 div(u64 a,u64 b){
    if(nan(a) || nan(b))return propagate_nan(a,b);
    const u64 sign=(a^b)&sign_bit;
    if((zero(a) && zero(b)) || (infinite(a) && infinite(b)))return quiet_nan;
    if(zero(b) || infinite(a))return sign|infinity;
    if(zero(a) || infinite(b))return sign;
    auto left=normalized(a);
    const auto right=normalized(b);
    if(left.significand<right.significand){left.significand<<=1;--left.exponent;}
    u64 remainder=left.significand-right.significand;
    u64 quotient=1;
    for(int bit=0;bit<55;++bit){
        remainder<<=1;
        quotient<<=1;
        if(remainder>=right.significand){remainder-=right.significand;quotient|=1;}
    }
    return pack(sign,left.exponent-right.exponent,quotient|u64(remainder!=0));
}

static inline u64 sqrt(u64 value){
    if(nan(value))return value|quiet_bit;
    if(zero(value))return value;
    if(value&sign_bit)return quiet_nan;
    if(infinite(value))return value;
    auto parts=normalized(value);
    if(parts.exponent%2){--parts.exponent;parts.significand<<=1;}
    // 逐對讀取 112 位元被開方數；最後一位保留所有未取出的餘數。
    const u64 high=parts.significand>>6,low=parts.significand<<58;
    u64 remainder=0,root=0;
    for(int bit=110;bit>=0;bit-=2){
        const auto digits=bit>=64?(high>>(bit-64))&3ul:(low>>bit)&3ul;
        remainder=(remainder<<2)|digits;
        const u64 trial=(root<<2)|1ul;
        root<<=1;
        if(remainder>=trial){remainder-=trial;root|=1;}
    }
    return pack(0,parts.exponent/2,root|u64(remainder!=0));
}

static inline u64 rem(u64 a,u64 b){
    if(nan(a) || nan(b))return propagate_nan(a,b);
    if(infinite(a) || zero(b))return quiet_nan;
    if((a&~sign_bit)<(b&~sign_bit))return a;
    const auto left=normalized(a),right=normalized(b);
    u64 remainder=left.significand;
    for(int bit=left.exponent-right.exponent;bit>0;--bit){
        if(remainder>=right.significand)remainder-=right.significand;
        if(!remainder)return a&sign_bit;
        remainder<<=1;
    }
    if(remainder>=right.significand)remainder-=right.significand;
    if(!remainder)return a&sign_bit;
    const int shift=leading(remainder)-11;
    return pack(a&sign_bit,right.exponent-shift,remainder<<(shift+3));
}

static inline u64 mod(u64 a,u64 b){
    const auto remainder=rem(a,b);
    if(nan(remainder))return remainder;
    if(zero(remainder))return b&sign_bit;
    return (a^b)&sign_bit?add(remainder,b):remainder;
}

enum RoundMode {toward_zero,toward_minus,toward_plus,nearest_even,nearest_away};

static inline u64 round_integer(u64 value,RoundMode mode){
    const u64 sign=value&sign_bit,absolute=value&~sign_bit;
    const int exponent=int(absolute>>52)-1023;
    if(absolute>=infinity || exponent>=52 || !absolute)return value;
    const bool outward=(mode==toward_minus && sign) || (mode==toward_plus && !sign);
    if(exponent<0){
        constexpr u64 midpoint=0x3fe0000000000000ul,one=0x3ff0000000000000ul;
        const bool increment=outward || ((mode==nearest_even || mode==nearest_away) &&
            (absolute>midpoint || (absolute==midpoint && mode==nearest_away)));
        return increment?sign|one:sign;
    }
    const u64 unit=1ul<<(52-exponent),tail=absolute&(unit-1);
    const bool halfway=tail==(unit>>1);
    const bool increment=(outward && tail) || ((mode==nearest_even || mode==nearest_away) &&
        (tail>(unit>>1) || (halfway && (mode==nearest_away || (absolute&unit)))));
    return sign|((absolute&~(unit-1))+(increment?unit:0));
}

static inline u64 ldexp(u64 value,int power){
    if(zero(value) || infinite(value) || nan(value))return value;
    const auto parts=normalized(value);
    power=power>4096?4096:power < -4096?-4096:power;
    return pack(value&sign_bit,parts.exponent+power,parts.significand<<3);
}

static inline int exponent_part(u64 value){
    if(zero(value) || infinite(value) || nan(value))return 0;
    return normalized(value).exponent+1;
}
static inline u64 significand_part(u64 value){
    return ldexp(value,-exponent_part(value));
}
static inline u64 fraction_part(u64 value){
    if(infinite(value))return value&sign_bit;
    const auto fraction_value=sub(value,round_integer(value,toward_zero));
    return zero(fraction_value)?value&sign_bit:fraction_value;
}

static inline bool eq(u64 a,u64 b){
    return !(nan(a) || nan(b)) && (a==b || (zero(a) && zero(b)));
}
static inline bool lt(u64 a,u64 b){
    if(nan(a) || nan(b) || (zero(a) && zero(b)))return false;
    if((a^b)&sign_bit)return (a&sign_bit)!=0;
    return a&sign_bit?a>b:a<b;
}
static inline u64 from_integer(u64 value,u64 sign){
    if(!value)return sign;
    const int exponent=63-leading(value);
    const u64 significand=exponent>55?shift_right_jam(value,exponent-55):value<<(55-exponent);
    return pack(sign,exponent,significand);
}
static inline u64 magnitude_integer(u64 value){
    const auto parts=unpack(value);
    if(parts.exponent<0 || parts.exponent>63)return 0;
    return parts.exponent>=52?parts.significand<<(parts.exponent-52):
        parts.significand>>(52-parts.exponent);
}
static inline u64 to_integer(u64 value){
    const u64 magnitude=magnitude_integer(value);
    return value&sign_bit?0ul-magnitude:magnitude;
}
static inline u64 min(u64 a,u64 b){return nan(a)?b:nan(b)?a:lt(a,b)?a:zero(a)&&zero(b)?a|b:b;}
static inline u64 max(u64 a,u64 b){return nan(a)?b:nan(b)?a:lt(a,b)?b:zero(a)&&zero(b)?a&b:a;}
static inline u64 sign(u64 value){
    if(zero(value))return 0;
    return (value&sign_bit)|0x3ff0000000000000ul;
}

static inline u64 from_f32_bits(u32 value){
    const u64 sign=u64(value>>31)<<63;
    const int exponent=int((value>>23)&0xffu);
    const u64 man=value&0x7fffffu;
    if(exponent==0xff)return sign|infinity|(man<<29);
    if(exponent)return sign|(u64(exponent+896)<<52)|(man<<29);
    if(!man)return sign;
    const int shift=leading(man)-40;
    return sign|(u64(897-shift)<<52)|((man<<(29+shift))&fraction);
}
static inline u32 to_f32_bits(u64 value){
    const u32 sign=u32(value>>32)&0x80000000u;
    if(nan(value))return sign|0x7fc00000u|u32((value&fraction)>>29);
    if(infinite(value))return sign|0x7f800000u;
    if(zero(value))return sign;
    const auto parts=normalized(value);
    int exponent=parts.exponent;
    u64 significand=shift_right_jam(parts.significand,26);
    if(exponent < -126){
        significand=shift_right_jam(significand,-126-exponent);
        exponent=-126;
    }
    const u64 tail=significand&7ul;
    significand=(significand>>3)+u64(tail>4 || (tail==4 && (significand&8ul)));
    if(significand>=0x1000000ul){significand>>=1;++exponent;}
    if(exponent>127)return sign|0x7f800000u;
    const auto biased=significand>=0x800000ul?u32(exponent+127):0u;
    return sign|(biased<<23)|(u32(significand)&0x7fffffu);
}
} // namespace x64arm_fp64
)msl";

constexpr const char* gl_msl_fp64_matrix_source=R"msl(
namespace x64arm_fp64 {
template<typename V,uint C,uint R> struct Matrix {
    V columns[C];
    constexpr Matrix():columns{}{}
    template<typename... A> explicit constexpr Matrix(A... args):columns{V(args)...}{}
    explicit constexpr Matrix(ulong diagonal):columns{}{
        for(uint i=0;i<(C<R?C:R);++i)columns[i][i]=diagonal;
    }
    thread V& operator[](uint i) thread{return columns[i];}
    const thread V& operator[](uint i) const thread{return columns[i];}
    const constant V& operator[](uint i) const constant{return columns[i];}
    device V& operator[](uint i) device{return columns[i];}
    const device V& operator[](uint i) const device{return columns[i];}
    threadgroup V& operator[](uint i) threadgroup{return columns[i];}
    const threadgroup V& operator[](uint i) const threadgroup{return columns[i];}
};

template<uint N,typename M>
static inline ulong eliminate(thread M& rows,thread M& solution,bool solve){
    constexpr ulong one=0x3ff0000000000000ul;
    ulong determinant=one;
    for(uint col=0;col<N;++col){
        uint pivot=col;
        for(uint row=col+1;row<N;++row)
            if(lt(rows[col][pivot]&~sign_bit,rows[col][row]&~sign_bit))pivot=row;
        if(zero(rows[col][pivot]))return 0;
        if(pivot!=col){
            determinant^=sign_bit;
            for(uint i=0;i<N;++i){
                const auto input=rows[i][pivot];rows[i][pivot]=rows[i][col];rows[i][col]=input;
                if(solve){
                    const auto out=solution[i][pivot];solution[i][pivot]=solution[i][col];solution[i][col]=out;
                }
            }
        }
        const auto diagonal=rows[col][col];
        determinant=mul(determinant,diagonal);
        if(solve)for(uint i=0;i<N;++i){
            rows[i][col]=div(rows[i][col],diagonal);
            solution[i][col]=div(solution[i][col],diagonal);
        }
        for(uint row=solve?0:col+1;row<N;++row){
            if(row==col || zero(rows[col][row]))continue;
            const auto factor=solve?rows[col][row]:div(rows[col][row],diagonal);
            for(uint i=0;i<N;++i){
                rows[i][row]=i==col?0ul:sub(rows[i][row],mul(factor,rows[i][col]));
                if(solve)solution[i][row]=sub(solution[i][row],mul(factor,solution[i][col]));
            }
        }
    }
    return determinant;
}
template<uint N,typename M> static inline ulong determinant(M value){
    M unused;
    return eliminate<N>(value,unused,false);
}
template<uint N,typename M> static inline M inverse(M value){
    M result(0x3ff0000000000000ul);
    eliminate<N>(value,result,true);
    return result;
}
}
#define X64ARM_FP64_MATRIX(C,R) \
using ulong##C##x##R=x64arm_fp64::Matrix<ulong##R,C,R>; \
using packed_ulong##C##x##R=x64arm_fp64::Matrix<packed_ulong##R,C,R>;
X64ARM_FP64_MATRIX(2,2)
X64ARM_FP64_MATRIX(2,3)
X64ARM_FP64_MATRIX(2,4)
X64ARM_FP64_MATRIX(3,2)
X64ARM_FP64_MATRIX(3,3)
X64ARM_FP64_MATRIX(3,4)
X64ARM_FP64_MATRIX(4,2)
X64ARM_FP64_MATRIX(4,3)
X64ARM_FP64_MATRIX(4,4)
#undef X64ARM_FP64_MATRIX
)msl";
