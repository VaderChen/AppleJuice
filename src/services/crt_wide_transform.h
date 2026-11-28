#pragma once
namespace crt_wide_transform {
constexpr unsigned short upper=1,lower=2;
// 可從客體指標或經宿主記憶體服務讀取；不讀過第一個不符字元或 NUL。
template<class Read> unsigned short property(Read read){
    if(read(0)!='t' || read(1)!='o')return 0;
    const auto first=read(2);
    if(first!='u' && first!='l')return 0;
    const char* tail=first=='u'?"pper":"ower";
    for(unsigned i=0;i<4;++i)if(read(i+3)!=tail[i])return 0;
    return read(7)?0:first=='u'?upper:lower;
}
}
