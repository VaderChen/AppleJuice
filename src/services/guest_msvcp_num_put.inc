// 所有字元特化都寫入窄字元 printf 格式。成員版本的 x86 ABI 是 cdecl，this 在堆疊上。
namespace {
constexpr unsigned num_uppercase=0x0004, num_showbase=0x0008, num_showpoint=0x0010, num_showpos=0x0020;
constexpr unsigned num_oct=0x0400, num_hex=0x0800, num_basefield=0x0e00;
constexpr unsigned num_scientific=0x1000, num_fixed=0x2000, num_floatfield=0x3000;

char* format_prefix(char* out,unsigned flags,unsigned alternate) {
    *out++='%';
    if(flags & num_showpos)*out++='+';
    if(flags & alternate)*out++='#';
    return out;
}
char* integer_format(char* out,char length,const char* decimal,unsigned flags) {
    char* cursor=format_prefix(out,flags,num_showbase);
    if(length=='L'){
        *cursor++='I';
        *cursor++='6';
        *cursor++='4';
    }else *cursor++=length;
    switch(flags & num_basefield){
    case num_oct: *cursor++='o';break;
    case num_hex: *cursor++=(flags & num_uppercase)?'X':'x';break;
    default: *cursor++=*decimal;
    }
    *cursor='\0';
    return out;
}
enum class FloatFormat {Legacy,Hex,Upper,Current};
template<FloatFormat Mode>
char* float_format(char* out,char length,unsigned flags) {
    char* cursor=format_prefix(out,flags,num_showpoint);
    *cursor++='.';
    *cursor++='*';
    if(length)*cursor++=length;
    char conversion='g';
    switch(flags & num_floatfield){
    case num_scientific: conversion='e';break;
    case num_fixed: conversion='f';break;
    case num_floatfield: if constexpr(Mode!=FloatFormat::Legacy)conversion='a';break;
    }
    if constexpr(Mode==FloatFormat::Upper || Mode==FloatFormat::Current){
        if((flags & num_uppercase) && (Mode==FloatFormat::Current || conversion!='f'))
            conversion=static_cast<char>(conversion-'a'+'A');
    }
    *cursor++=conversion;
    *cursor='\0';
    return out;
}
}
EXPORT char* __cdecl guest_num_put_integer_char(char* out,char decimal,unsigned flags) {
    return integer_format(out,'l',&decimal,flags);
}
EXPORT char* __cdecl guest_num_put_integer_static(char* out,const char* type,unsigned flags) {
    return integer_format(out,type[0],type+1,flags);
}
EXPORT char* __cdecl guest_num_put_integer_member(const void*,char* out,const char* type,unsigned flags) {
    return guest_num_put_integer_static(out,type,flags);
}
EXPORT char* __cdecl guest_num_put_float_static(char* out,char length,unsigned flags) {
    return float_format<FloatFormat::Legacy>(out,length,flags);
}
#define NUM_FLOAT_METHOD(name,mode) \
    EXPORT char* __cdecl guest_num_put_float_##name(const void*,char* out,char length,unsigned flags) { \
        return float_format<FloatFormat::mode>(out,length,flags); \
    }
NUM_FLOAT_METHOD(legacy,Legacy)
NUM_FLOAT_METHOD(hex,Hex)
NUM_FLOAT_METHOD(upper,Upper)
NUM_FLOAT_METHOD(current,Current)
#undef NUM_FLOAT_METHOD
