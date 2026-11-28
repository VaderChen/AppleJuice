#pragma once
// 宿主 CRT 與客體 ctype<char> 的 C 語系共用位元遮罩。
constexpr unsigned short crt_classic_mask(unsigned c) {
    if (c>=128) return 0;
    const bool upper=c>='A' && c<='Z', lower=c>='a' && c<='z', digit=c>='0' && c<='9';
    unsigned mask=upper?1U:lower?2U:digit?4U:0U;
    if (c==' ' || (c>=9 && c<=13)) mask|=8;
    if (c>32 && c<127 && !upper && !lower && !digit) mask|=16;
    if (c<32 || c==127) mask|=32;
    if (c==' ') mask|=64;
    if (digit || (c>='a' && c<='f') || (c>='A' && c<='F')) mask|=128;
    return static_cast<unsigned short>(mask);
}
