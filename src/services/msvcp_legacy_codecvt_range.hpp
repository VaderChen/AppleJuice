#pragma once

namespace x64arm::msvcp_legacy_cvt {
// 舊版 VC 以成功產生過一個字元作為 ok 的依據。保留每次轉換實際耗用的輸入和產生的輸出位置。
template<class Memory> int read_units(Memory& m,typename Memory::Word state,typename Memory::Word at,typename Memory::Word last,
        typename Memory::Word next,typename Memory::Word to,typename Memory::Word limit,typename Memory::Word end){
    m.pointer(next,at);m.pointer(end,to);
    int status=at==last?0:1;
    while(at<last && limit>to && limit-to>=2){
        unsigned unit=0;
        const int count=m.decode(state,at,last,unit);
        if(count==-2){m.pointer(next,last);return status;}
        if(count<=0)return 2;
        m.write_unit(to,unit);
        at+=static_cast<unsigned>(count);to+=2;
        m.pointer(next,at);m.pointer(end,to);status=0;
    }
    return status;
}
template<class Memory> int write_units(Memory& m,typename Memory::Word at,typename Memory::Word last,typename Memory::Word next,
        typename Memory::Word to,typename Memory::Word limit,typename Memory::Word end){
    m.pointer(next,at);m.pointer(end,to);
    int status=at==last?0:1;
    while(last>at && last-at>=2 && to<limit){
        unsigned char bytes[8];
        const auto width=m.encode(m.read_unit(at),bytes);
        if(!width)return 2;
        if(width>limit-to)break;
        for(unsigned i=0;i<width;++i)m.write_byte(to+i,bytes[i]);
        to+=width;at+=2;
        m.pointer(next,at);m.pointer(end,to);status=0;
    }
    return status;
}
template<class Memory> int measure_bytes(Memory& m,typename Memory::Word state,typename Memory::Word at,
        typename Memory::Word last,typename Memory::Word max){
    typename Memory::Word count=0;
    while(at<last && count<max){
        unsigned unit;
        const int consumed=m.decode(state,at,last,unit);
        if(consumed<=0)break;
        at+=static_cast<unsigned>(consumed);++count;
    }
    return static_cast<int>(count);
}
// VC6 從 UTF-16 端計算在輸出位元組預算內可容納的單元數。VC7 起由多位元組端計算字元數。
template<class Memory> int measure_units(Memory& m,typename Memory::Word at,typename Memory::Word last,typename Memory::Word budget){
    typename Memory::Word count=0;
    while(last>at && last-at>=2 && budget){
        unsigned char bytes[8];
        const auto width=m.encode(m.read_unit(at),bytes);
        if(!width || width>budget)break;
        budget-=width;at+=2;++count;
    }
    return static_cast<int>(count);
}
}
