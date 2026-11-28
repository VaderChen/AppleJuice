#pragma once
#include "msvcp_lockit_exports.hpp"

namespace x64arm::msvcp_numpunct {
// VC6～VC9 的五個虛擬方法緊接在解構函式後。隱藏字串回傳值由呼叫端提供。
struct Entry {std::string_view x86,x64,small,shared; bool native_wchar; unsigned first=60;};
#define PUNCT_STRING(T) "?AV?$basic_string@" T "U?$char_traits@" T "@std@@V?$allocator@" T "@2@@2@"
#define PUNCT_METHOD(F,M,T,A,R,S,C) {"?" M "@?$" F "@" T "@std@@" A "BE" R "XZ", \
                                   "?" M "@?$" F "@" T "@std@@" A "EBA" R "XZ",S,C,T[0]=='_'}
#define PUNCT_PAIR(F,M,T,R,S,C,V) PUNCT_METHOD(F,M,T,"Q",R,V,V),PUNCT_METHOD(F,"do_" M,T,"M",R,S,C)
#define PUNCT_SET(T,W) \
    PUNCT_PAIR("numpunct","decimal_point",T,T,"punct_decimal" W,"punct_decimal" W,"punct_call_decimal" W), \
    PUNCT_PAIR("numpunct","thousands_sep",T,T,"punct_thousands" W,"punct_thousands" W,"punct_call_thousands" W), \
    PUNCT_PAIR("numpunct","grouping",T,PUNCT_STRING("D"),"punct_group","punct_cow_group","punct_call_group"), \
    PUNCT_PAIR("numpunct","falsename",T,PUNCT_STRING(T),"punct_false" W,"punct_cow_false" W,"punct_call_false"), \
    PUNCT_PAIR("numpunct","truename",T,PUNCT_STRING(T),"punct_true" W,"punct_cow_true" W,"punct_call_true"), \
    {"?_Tidy@?$numpunct@" T "@std@@AAEXXZ","?_Tidy@?$numpunct@" T "@std@@AEAAXXZ","punct_tidy","",T[0]=='_',70}
inline constexpr Entry entries[]{PUNCT_SET("D","8"),PUNCT_SET("G","16"),PUNCT_SET("_W","16")};
// 貨幣 facet 與 numpunct 的前三個欄位及前五個虛擬方法共用 ABI。
#define MONEY_PAIR(M,T,R,S,C,V) PUNCT_PAIR("_Mpunct",M,T,R,S,C,V)
#define MONEY_SET(T,W) \
    MONEY_PAIR("decimal_point",T,T,"punct_decimal" W,"punct_decimal" W,"punct_call_decimal" W), \
    MONEY_PAIR("thousands_sep",T,T,"punct_thousands" W,"punct_thousands" W,"punct_call_thousands" W), \
    MONEY_PAIR("grouping",T,PUNCT_STRING("D"),"punct_group","punct_cow_group","punct_call_group"), \
    MONEY_PAIR("curr_symbol",T,PUNCT_STRING(T),"punct_false" W,"punct_cow_false" W,"punct_call_false"), \
    MONEY_PAIR("positive_sign",T,PUNCT_STRING(T),"punct_true" W,"punct_cow_true" W,"punct_call_true"), \
    MONEY_PAIR("negative_sign",T,PUNCT_STRING(T),"money_negative" W,"money_cow_negative" W,"money_call_negative"), \
    MONEY_PAIR("frac_digits",T,"H","money_digits","money_digits","money_call_digits"), \
    MONEY_PAIR("pos_format",T,"?AUpattern@money_base@2@","money_pos","money_pos","money_call_pos"), \
    MONEY_PAIR("neg_format",T,"?AUpattern@money_base@2@","money_neg","money_neg","money_call_neg"), \
    {"?_Tidy@?$_Mpunct@" T "@std@@AAEXXZ","?_Tidy@?$_Mpunct@" T "@std@@AEAAXXZ","money_tidy","",T[0]=='_',70}
inline constexpr Entry money_entries[]{MONEY_SET("D","8"),MONEY_SET("G","16"),MONEY_SET("_W","16")};
#undef MONEY_SET
#undef MONEY_PAIR
#undef PUNCT_SET
#undef PUNCT_PAIR
#undef PUNCT_METHOD
#undef PUNCT_STRING
inline constexpr bool supports(const msvcp_lockit::Module& module,const Entry& entry,bool win32){
    return !module.managed && module.version>=entry.first && module.version<=90 && (module.version!=60 || !entry.native_wchar)
        && (win32 || (module.version!=70 && module.version!=71));
}
}
