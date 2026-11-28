#pragma once

// Windows 的抽象控制字由 x87 與 SSE2 共用，精度與次正規數模式分屬不同單元。
namespace x64arm::crt_control_word {
constexpr unsigned exceptions[]{0x10,0x80000,8,4,2,1};
constexpr unsigned common_mask=0x8031f;
constexpr unsigned x87_mask=common_mask|0x70000;
constexpr unsigned sse_mask=common_mask|0x3000000;

constexpr unsigned exception_word(unsigned raw){
    unsigned result=0;
    for(unsigned i=0;i<6;++i)if(raw&(1U<<i))result|=exceptions[i];
    return result;
}
constexpr unsigned exception_bits(unsigned word){
    unsigned result=0;
    for(unsigned i=0;i<6;++i)if(word&exceptions[i])result|=1U<<i;
    return result;
}
constexpr unsigned x87_word(unsigned raw){
    const unsigned precision=raw&0x300;
    return exception_word(raw)|((raw>>2)&0x300)|
        (precision==0?0x20000U:precision==0x200?0x10000U:0U)|
        ((raw&0x1000)?0x40000U:0U);
}
constexpr unsigned sse_word(unsigned raw){
    const bool flush=(raw&0x8000)!=0,zero=(raw&0x40)!=0;
    return exception_word(raw>>7)|((raw>>5)&0x300)|
        (flush?(zero?0x1000000U:0x3000000U):(zero?0x2000000U:0U));
}
constexpr unsigned merge(unsigned old,unsigned requested,unsigned mask){
    return (old&~mask)|(requested&mask);
}
constexpr unsigned short update_x87(unsigned short raw,unsigned requested,unsigned mask){
    const unsigned old=x87_word(raw),word=merge(old,requested,mask&x87_mask);
    if(word==old)return raw;
    const unsigned precision=word&0x30000;
    const unsigned encoded=exception_bits(word)|((word&0x300)<<2)|
        (precision==0?0x300U:precision==0x10000?0x200U:0U)|
        ((word&0x40000)?0x1000U:0U);
    return static_cast<unsigned short>((raw&~0x1f3fU)|encoded);
}
constexpr unsigned update_sse(unsigned raw,unsigned requested,unsigned mask,bool clear_status){
    const unsigned old=sse_word(raw),word=merge(old,requested,mask&sse_mask);
    if(word==old)return raw;
    const unsigned denormal=word&0x3000000;
    const unsigned encoded=(exception_bits(word)<<7)|((word&0x300)<<5)|
        (denormal==0x1000000?0x8040U:denormal==0x2000000?0x40U:denormal==0x3000000?0x8000U:0U);
    return (raw&~(clear_status?0xffffU:0xffc0U))|encoded;
}
constexpr unsigned combined(unsigned x87,unsigned sse){
    return x87|sse|(((x87^sse)&common_mask)?0x80000000U:0U);
}
}
