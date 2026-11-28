#pragma once
#include <openssl/bn.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>

namespace x64arm::crt_float {
constexpr std::uint64_t integer_bit=UINT64_C(1)<<63;
constexpr int extended_bias=16383;
struct Extended {std::uint64_t significand{};std::uint16_t sign_exp{};};
enum class Range { Normal, Underflow, Overflow };
struct Conversion {Extended value;Range range{};};

// 只在宿主不能以原生浮點表示的十位元組格式使用整數運算；暫存大數同一次釋放。
class Integers {
    std::unique_ptr<BN_CTX,decltype(&BN_CTX_free)> context_{BN_CTX_new(),BN_CTX_free};
public:
    Integers(){if(!context_)throw std::bad_alloc();BN_CTX_start(context_.get());}
    ~Integers(){BN_CTX_end(context_.get());}
    BN_CTX* context()const{return context_.get();}
    BIGNUM* get(){auto* n=BN_CTX_get(context());if(!n)throw std::bad_alloc();return n;}
    static void check(int ok){if(!ok)throw std::bad_alloc();}
    void multiply_power_five(BIGNUM* n,int exponent){
        if(!exponent)return;
        auto* base=get();auto* power=get();auto* factor=get();
        check(BN_set_word(base,5));check(BN_set_word(power,static_cast<unsigned>(exponent)));
        check(BN_exp(factor,base,power,context()));check(BN_mul(n,n,factor,context()));
    }
};

inline Conversion extended_from_token(std::string_view token){
    const auto sign=static_cast<std::uint16_t>(token.starts_with('-')?0x8000:0);
    if(token.starts_with('-') || token.starts_with('+'))token.remove_prefix(1);
    const auto infinity=[&](Range range){return Conversion{{integer_bit,static_cast<std::uint16_t>(sign|0x7fff)},range};};
    if(token=="inf")return infinity(Range::Normal);
    if(token=="nan(ind)")return {{integer_bit|(integer_bit>>1),0xffff}};
    if(token=="nan(snan)")return {{integer_bit|1,static_cast<std::uint16_t>(sign|0x7fff)}};
    if(token=="nan")return {{UINT64_MAX,static_cast<std::uint16_t>(sign|0x7fff)}};
    const bool hex=token.starts_with("0x");
    if(hex)token.remove_prefix(2);
    const auto split=token.find(hex?'p':'e');
    const auto mantissa=token.substr(0,split);
    const auto dot=mantissa.find('.');
    const auto whole=dot==mantissa.npos?mantissa.size():dot;
    const int weight=hex?4:1;
    // 任一 x87 相鄰值的中點都是有限小數，分母至多 2^16446。
    // 保留超過中點所需的有效位，剩餘非零位只影響平手時向哪一側捨入。
    const std::size_t keep=hex?32:16512;
    std::string digits;
    std::int64_t leading=0;bool sticky=false;
    for(const auto c:mantissa){
        if(c=='.')continue;
        if(digits.empty() && c=='0'){++leading;continue;}
        if(digits.size()<keep)digits.push_back(c);else sticky|=c!='0';
    }
    if(digits.empty())return {{0,sign}};
    std::int64_t order=(static_cast<std::int64_t>(whole)-leading-1)*weight;
    if(split!=token.npos){
        auto exponent=token.substr(split+1);const bool minus=exponent.starts_with('-');
        if(minus || exponent.starts_with('+'))exponent.remove_prefix(1);
        std::int64_t value=0;
        const auto bound=static_cast<std::int64_t>(mantissa.size())*weight+20000;
        for(const auto c:exponent)value=std::min(bound,value*10+(c-'0'));
        order+=minus?-value:value;
    }
    if(order>(hex?16383:4932))return infinity(Range::Overflow);
    if(order<(hex?-16465:-4956))return {{0,sign},Range::Underflow};
    while(digits.size()>1 && digits.back()=='0')digits.pop_back();
    const auto scale=static_cast<int>(order)-weight*static_cast<int>(digits.size()-1);
    Integers work;
    auto* numerator=work.get();auto* denominator=work.get();
    auto* aligned=work.get();auto* rounded=work.get();auto* remainder=work.get();
    Integers::check(hex?BN_hex2bn(&numerator,digits.c_str()):BN_dec2bn(&numerator,digits.c_str()));
    Integers::check(BN_one(denominator));
    if(!hex)work.multiply_power_five(scale>=0?numerator:denominator,std::abs(scale));
    const int estimate=BN_num_bits(numerator)-BN_num_bits(denominator);
    int compare;
    if(estimate>=0){
        Integers::check(BN_lshift(aligned,denominator,estimate));compare=BN_cmp(numerator,aligned);
    }else{
        Integers::check(BN_lshift(aligned,numerator,-estimate));compare=BN_cmp(aligned,denominator);
    }
    int exponent=estimate+scale-(compare<0);
    if(exponent>16383)return infinity(Range::Overflow);
    const int shift=scale+63-std::max(exponent,-16382);
    auto* operand=shift>=0?numerator:denominator;
    Integers::check(BN_lshift(operand,operand,std::abs(shift)));
    Integers::check(BN_div(rounded,remainder,numerator,denominator,work.context()));
    Integers::check(BN_lshift1(remainder,remainder));
    const auto half=BN_cmp(remainder,denominator);
    if(half>0 || (half==0 && (sticky || BN_is_odd(rounded))))Integers::check(BN_add_word(rounded,1));
    if(BN_num_bits(rounded)>64){
        Integers::check(BN_rshift1(rounded,rounded));
        if(++exponent>16383)return infinity(Range::Overflow);
    }
    std::array<unsigned char,8> bytes{};
    if(BN_bn2binpad(rounded,bytes.data(),8)!=8)throw std::bad_alloc();
    std::uint64_t significand=0;
    for(const auto byte:bytes)significand=(significand<<8)|byte;
    const int biased=(significand&integer_bit)?std::max(exponent,-16382)+extended_bias:0;
    // 傳統轉換器先以額外 16 位精度檢查範圍，之後才輸出 10 位元組。
    return {{significand,static_cast<std::uint16_t>(sign|biased)},exponent< -16462?Range::Underflow:Range::Normal};
}

struct DecimalOutput {
    int point{};
    char sign{' '};
    std::string text{"0"};
    std::string discarded;
    bool finite{true};
};
inline DecimalOutput extended_to_digits(Extended value,std::int32_t precision,bool fractional){
    DecimalOutput output;
    if(value.sign_exp&0x8000)output.sign='-';
    const int exponent=value.sign_exp&0x7fff;
    if(exponent==0x7fff){
        output.point=1;output.finite=false;
        output.text=value.significand==integer_bit?"1#INF":(value.significand&(integer_bit>>1))?"1#QNAN":"1#SNAN";
        return output;
    }
    if(!value.significand)return output;
    Integers work;auto* exact=work.get();
    std::array<unsigned char,8> bytes{};
    for(unsigned i=0;i<8;++i)bytes[i]=static_cast<unsigned char>(value.significand>>(8*i));
    if(!BN_lebin2bn(bytes.data(),8,exact))throw std::bad_alloc();
    const int shift=std::max(exponent,1)-extended_bias-63;
    if(shift>=0)Integers::check(BN_lshift(exact,exact,shift));
    else work.multiply_power_five(exact,-shift);
    const auto release=[](char* ptr){OPENSSL_free(ptr);};
    std::unique_ptr<char,decltype(release)> decimal(BN_bn2dec(exact),release);
    if(!decimal)throw std::bad_alloc();
    std::string digits(decimal.get());
    const auto point=static_cast<int>(digits.size())+std::min(shift,0);
    const auto count=std::min<std::int64_t>(21,static_cast<std::int64_t>(precision)+(fractional?point:0));
    if(count<=0)return output;
    output.point=point;
    const auto n=static_cast<std::size_t>(count);
    const char guard=n<digits.size()?digits[n]:'0';
    digits.resize(n,'0');
    if(guard>='5'){
        auto at=digits.size();
        while(at && digits[at-1]=='9')digits[--at]='0';
        if(at)++digits[at-1];else{digits[0]='1';++output.point;}
    }
    const auto length=digits.find_last_not_of('0')+1;
    output.text=digits.substr(0,length);
    if(length<n){output.discarded=digits.substr(length+1);output.discarded.push_back(guard);}
    return output;
}
}
