// 先提升成 int 再檢查範圍，字元上界不會回繞；重疊時依數字、小寫、大寫順序判定。
static int hex_digit(int value,int zero,int lower,int upper){
    if(static_cast<unsigned>(value-zero)<10)return value-zero;
    if(static_cast<unsigned>(value-lower)<6)return 10+value-lower;
    if(static_cast<unsigned>(value-upper)<6)return 10+value-upper;
    return -1;
}
#define HEX_ENTRY(name,abi,unit) \
    EXPORT int abi name(const void*,unit value,unit zero,unit lower,unit upper){return hex_digit(value,zero,lower,upper);}
HEX_ENTRY(ng9_hex8,MEMBER,signed char)
HEX_ENTRY(ng9_hex16,MEMBER,unsigned short)
HEX_ENTRY(ng10_hex8,__cdecl,signed char)
HEX_ENTRY(ng10_hex16,__cdecl,unsigned short)
#undef HEX_ENTRY
