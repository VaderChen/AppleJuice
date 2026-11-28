#pragma once

// 早期 STL 先取得 binary64，再逐次做十進位縮放，最後才轉成 float。
// 結果固定後即可結束，極端的 LONG 指數也能保留溢位、下溢及有向捨入的結果。
static inline double legacy_decimal_scale(double value,int power){
    if(value!=value)return value;
    while(power){
        const volatile double next=power>0?value*10.0:value/10.0;
        if(next==value)break;
        value=next;
        power+=power>0?-1:1;
    }
    return value;
}
