#pragma once
#include "property_set_stream.hpp"

namespace x64arm::property_set {
// 只讀長度與型別即可界定一筆 TypedPropertyValue，呼叫端可以提供較大的緩衝區。
template<class Read32>
class ValueExtent {
public:
    ValueExtent(Read32 read,std::uint64_t limit):read_(read),limit_(limit){}
    std::size_t measure(){value(0);return static_cast<std::size_t>(position_);}
private:
    Read32 read_;
    std::uint64_t limit_,position_{};
    void take(std::uint64_t bytes){
        if(bytes>limit_-position_)throw Invalid{};
        position_+=bytes;
    }
    std::uint32_t word(){
        const auto at=position_;take(4);return read_(at);
    }
    void padded(std::uint64_t bytes){take((bytes+3)&~UINT64_C(3));}
    static unsigned fixed(unsigned type){
        if(type==14 || type==72)return 16;
        return scalar_width(type).value_or(0);
    }
    void counted(unsigned type){
        const auto n=word();
        if(type==71 && n<4)throw Invalid{};
        padded(type==31?std::uint64_t{n}*2:n);
    }
    void sequence(unsigned kind,std::uint64_t count,unsigned depth){
        if(const auto width=fixed(kind)){
            if(count>(limit_-position_)/width)throw Invalid{};
            padded(count*width);return;
        }
        if(count>(limit_-position_)/4)throw Invalid{};
        if(kind!=8 && kind!=30 && kind!=31 && kind!=71 && kind!=12)throw Invalid{};
        for(std::uint64_t i=0;i<count;++i){
            if(kind==12)value(depth+1);else counted(kind);
        }
    }
    void value(unsigned depth){
        if(depth>32)throw Invalid{};
        const auto type=word(),kind=type&0xfffU;
        if(type==(0x1000U|kind)){sequence(kind,word(),depth);return;}
        if(type==(0x2000U|kind)){
            if(word()!=kind)throw Invalid{};
            const auto dims=word();
            if(!dims || dims>31)throw Invalid{};
            std::uint64_t count=1;
            for(unsigned i=0;i<dims;++i){
                const auto size=word();take(4);
                if(size && count>UINT32_MAX/size)throw Invalid{};
                count*=size;
            }
            sequence(kind,count,depth);return;
        }
        if(type<=1)return;
        if(const auto width=fixed(type)){padded(width);return;}
        if(type==73)take(16);
        if(type==8 || type==30 || type==31 || (type>=65 && type<=71) || type==73){counted(type);return;}
        throw Invalid{};
    }
};
}
