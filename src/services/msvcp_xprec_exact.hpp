#pragma once
#include "crt_extended_float.hpp"
#include "msvcp_xprec_ops.h"
#include "x64arm/memory.hpp"
#include <bit>

namespace x64arm::msvcp_xprec {
// 客體常式先處理單一字及可精確完成的運算。多字抵消、乘積、倒數及開根號
// 先用整數保存全部有效位，最後才依客體字數與捨入方式拆回 IEEE 值。
template<unsigned Width> class Exact {
    static constexpr int fraction=Width==32?23:52,bias=Width==32?127:1023;
    static constexpr int minimum=1-bias-fraction,base=2*minimum-2;
    static constexpr std::uint64_t leading=UINT64_C(1)<<fraction,sign=UINT64_C(1)<<(Width-1);
    static constexpr std::uint64_t infinity=std::uint64_t(2*bias+1)<<fraction;
    static constexpr unsigned bytes=Width/8;
    crt_float::Integers work;
    GuestMemory& memory;
    unsigned rounding;
    static void check(int ok){crt_float::Integers::check(ok);}
    void read(BIGNUM* total,std::uint64_t p,int count,BIGNUM* term){
        for(int i=0;i<count;++i){
            const auto raw=memory.load(GuestAddress{p+std::uint64_t(i)*bytes},Width);
            const auto mag=raw&~sign;
            if(!mag)break;
            const auto exp=static_cast<int>(mag>>fraction);
            const auto mantissa=(mag&(leading-1))|(exp?leading:0);
            check(BN_set_word(term,mantissa));
            if(exp)check(BN_lshift(term,term,exp-1));
            BN_set_negative(term,(raw&sign)!=0);
            check(BN_add(total,total,term));
        }
    }
    // 將非負整數的平方根取整，另保留餘數是否非零以處理最後一字的中點。
    bool square_root(BIGNUM* result,const BIGNUM* value){
        auto* step=work.get();
        check(BN_set_bit(result,(BN_num_bits(value)+1)/2));
        for(;;){
            check(BN_div(step,nullptr,value,result,work.context()));
            check(BN_add(step,step,result));
            check(BN_rshift1(step,step));
            if(BN_cmp(step,result)>=0)break;
            check(BN_copy(result,step)!=nullptr);
        }
        check(BN_sqr(step,result,work.context()));
        return BN_cmp(value,step)!=0;
    }
    static std::uint64_t encode(std::uint64_t magnitude,int power,bool negative){
        const auto signed_bit=negative?sign:0;
        if(!magnitude)return signed_bit;
        const int top=static_cast<int>(std::bit_width(magnitude))-1;
        const int exponent=top+power;
        if(exponent>bias)return signed_bit|infinity;
        if(exponent<1-bias)return signed_bit|(magnitude<<(power-minimum));
        const auto normalized=top<=fraction?magnitude<<(fraction-top):magnitude>>(top-fraction);
        return signed_bit|(std::uint64_t(exponent+bias)<<fraction)|(normalized&(leading-1));
    }
    void put(std::uint64_t out,int index,std::uint64_t raw){
        memory.store(GuestAddress{out+std::uint64_t(index)*bytes},Width,raw);
    }
    unsigned emit(BIGNUM* numerator,const BIGNUM* denominator,bool positive_tail,std::uint64_t out,int count){
        auto* magnitude=work.get();auto* unit=work.get();auto* digit=work.get();
        auto* rem=work.get();auto* distance=work.get();
        for(int i=0;i<count;++i){
            if(BN_is_zero(numerator)){put(out,i,0);break;}
            const bool negative=BN_is_negative(numerator);
            check(BN_copy(magnitude,numerator)!=nullptr);BN_set_negative(magnitude,0);
            const int diff=BN_num_bits(magnitude)-BN_num_bits(denominator);
            int compare;
            if(diff>=0){check(BN_lshift(unit,denominator,diff));compare=BN_cmp(magnitude,unit);}
            else{check(BN_lshift(unit,magnitude,-diff));compare=BN_cmp(unit,denominator);}
            const int exponent=diff+base-(compare<0);
            const bool last=i==count-1;
            const int bits=last?fraction+1:(fraction+1)/2;
            const int power=std::max(minimum,exponent+1-bits);
            check(BN_lshift(unit,denominator,power-base));
            check(BN_div(digit,rem,magnitude,unit,work.context()));
            const bool lost=!BN_is_zero(rem) || positive_tail;
            check(BN_sub(distance,unit,rem));
            const int halfway=BN_cmp(rem,distance);
            bool increment=false;
            if(last && lost){
                if(rounding==0)increment=halfway>0 || (!halfway && (positive_tail?!negative:BN_is_odd(digit)));
                else if(rounding==1)increment=negative;
                else if(rounding==2)increment=!negative;
            }else if(!last && !BN_is_zero(rem)){
                // 借位可能跨過許多個零位。保留較高的整字與小的反號餘數，
                // 例如 1−2^-1000 仍可由兩個 double 完整表示。
                increment=BN_num_bits(distance)+bits<BN_num_bits(unit);
            }
            if(increment)check(BN_add_word(digit,1));
            auto raw=encode(BN_get_word(digit),power,negative);
            if((raw&~sign)==infinity){
                if(rounding==3 || (rounding==1 && !negative) || (rounding==2 && negative))--raw;
                put(out,i,raw);
                if(!last)put(out,i+1,0);
                return 5; // FE_OVERFLOW | FE_INEXACT
            }
            put(out,i,raw);
            if(last)return lost?(1U|((raw&~sign)<leading?2U:0U)):0U;
            if(!(raw&~sign)){
                // 已抵達最小次正規數；所有剩餘字均無法再提高精度。
                const auto rounded=emit(numerator,denominator,positive_tail,out+std::uint64_t(i)*bytes,1);
                put(out,i+1,0);
                return rounded;
            }
            check(BN_copy(numerator,increment?distance:rem)!=nullptr);
            BN_set_negative(numerator,negative!=increment);
        }
        return 0;
    }
public:
    Exact(GuestMemory& m,unsigned rc):memory(m),rounding(rc){}
    unsigned calculate(StlExpansionOp op,std::uint64_t p,int n,std::uint64_t q,int m,std::uint64_t out,int count){
        if(count<=0)return 0;
        auto* left=work.get();auto* right=work.get();auto* term=work.get();
        auto* number=work.get();auto* denominator=work.get();check(BN_one(denominator));
        read(left,p,n,term);
        bool tail=false;
        switch(op){
        case StlExpansionOp::Add:case StlExpansionOp::Subtract:case StlExpansionOp::Multiply:
            read(right,q,m,term);
            if(op==StlExpansionOp::Multiply){
                check(BN_mul(number,left,right,work.context()));
                check(BN_lshift(number,number,2*minimum-base));
            }else{
                check(op==StlExpansionOp::Add?BN_add(number,left,right):BN_sub(number,left,right));
                check(BN_lshift(number,number,minimum-base));
            }
            break;
        case StlExpansionOp::Round:
            check(BN_lshift(number,left,minimum-base));break;
        case StlExpansionOp::Reciprocal:
            if(BN_is_zero(left)){put(out,0,infinity);if(count>1)put(out,1,0);return 0;}
            check(BN_set_bit(number,-minimum-base));BN_set_negative(number,BN_is_negative(left));
            check(BN_copy(denominator,left)!=nullptr);BN_set_negative(denominator,0);
            break;
        case StlExpansionOp::SquareRoot:
            if(BN_is_negative(left)){put(out,0,infinity|(leading>>1));if(count>1)put(out,1,0);return 16;}
            if(!BN_is_zero(left)){
                check(BN_lshift(term,left,minimum-2*base));
                tail=square_root(number,term);
            }
            break;
        case StlExpansionOp::DecimalScale:{
            // 首字到最小次正規數的整段指數差仍小於此十進位冪次的效果。
            // 先處理 INT_MIN／INT_MAX，避免為飽和值配置龐大的 5^m。
            constexpr int limit=(bias-minimum)/3+4;
            if(m>limit || m< -limit){
                const bool negative=BN_is_negative(left);
                const bool toward_magnitude=(rounding==1 && negative) || (rounding==2 && !negative);
                const auto mag=m>0?(rounding==0 || toward_magnitude?infinity:infinity-1):(toward_magnitude?1U:0U);
                put(out,0,(negative?sign:0)|mag);if(count>1)put(out,1,0);
                return m>0?5U:3U;
            }
            check(BN_lshift(number,left,minimum-base));
            auto* factor=m>=0?number:denominator;
            const int exponent=m<0?-m:m;
            work.multiply_power_five(factor,exponent);
            check(BN_lshift(factor,factor,exponent));
            break;
        }
        }
        return emit(number,denominator,tail,out,count);
    }
};
}
