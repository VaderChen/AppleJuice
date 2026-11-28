#pragma once
#include "msvcp_lockit_exports.hpp"

namespace x64arm::msvcp_num_put_output {
enum class Op {Span, Bytes, Repeat, Grouped, Integer, Floating, MoneySpan, MoneyRepeat};
struct Entry {
    std::string_view x86,x64;
    unsigned first,last;
    unsigned kind;
    Op op;
};
#define OUTPUT_OWNER(T) "@?$num_put@" T "V?$ostreambuf_iterator@" T "U?$char_traits@" T "@std@@@std@@@std@@"
#define OUTPUT_ITER(T) "?AV?$ostreambuf_iterator@" T "U?$char_traits@" T "@std@@@2@V32@"
#define OUTPUT_ENTRY(T,M,K,A,B,X,Y,low,high) \
    {"?" M OUTPUT_OWNER(T) A OUTPUT_ITER(T) X "@Z","?" M OUTPUT_OWNER(T) B OUTPUT_ITER(T) Y "@Z",low,high,T[0]=='D'?0U:T[0]=='G'?1U:2U,Op::K}
#define OUTPUT_ENTRIES(T,first,backref) \
    OUTPUT_ENTRY(T,"_Fput",Floating,"KA","KA","AAVios_base@2@" T "PBDII","AEAVios_base@2@" T "PEBD_K" backref,first,60), \
    OUTPUT_ENTRY(T,"_Fput",Floating,"KA","KA","AAVios_base@2@" T "PBDIIII","AEAVios_base@2@" T "PEBD_K" backref backref backref,70,70), \
    OUTPUT_ENTRY(T,"_Fput",Floating,"ABA","AEBA","AAVios_base@2@" T "PBDIIII","AEAVios_base@2@" T "PEBD_K" backref backref backref,71,120), \
    OUTPUT_ENTRY(T,"_Fput",Floating,"ABA","AEBA","AAVios_base@2@" T "PBDI","AEAVios_base@2@" T "PEBD_K",140,140), \
    OUTPUT_ENTRY(T,"_Iput",Integer,"KA","KA","AAVios_base@2@" T "PADI","AEAVios_base@2@" T "PEAD_K",first,70), \
    OUTPUT_ENTRY(T,"_Iput",Integer,"ABA","AEBA","AAVios_base@2@" T "PADI","AEAVios_base@2@" T "PEAD_K",71,140), \
    OUTPUT_ENTRY(T,"_Put",Span,"KA","KA","PB" T "I","PEB" T "_K",first,70), \
    OUTPUT_ENTRY(T,"_Putc",Bytes,"KA","KA","PBDI","PEBD_K",first,70), \
    OUTPUT_ENTRY(T,"_Rep",Repeat,"KA","KA",T "I",T "_K",first,70), \
    OUTPUT_ENTRY(T,"_Put",Span,"ABA","AEBA","PB" T "I","PEB" T "_K",71,140), \
    OUTPUT_ENTRY(T,"_Putc",Bytes,"ABA","AEBA","PBDI","PEBD_K",71,100), \
    OUTPUT_ENTRY(T,"_Rep",Repeat,"ABA","AEBA",T "I",T "_K",71,140), \
    OUTPUT_ENTRY(T,"_Putgrouped",Grouped,"ABA","AEBA","PBDI" T,"PEBD_K" T,71,100)
#define MONEY_OUTPUT(T,M,K,X,Y,L,H) \
    {"?" M "@?$money_put@" T "V?$ostreambuf_iterator@" T "U?$char_traits@" T "@std@@@std@@@std@@CA" OUTPUT_ITER(T) X "@Z", \
     "?" M "@?$money_put@" T "V?$ostreambuf_iterator@" T "U?$char_traits@" T "@std@@@std@@@std@@CA" OUTPUT_ITER(T) Y "@Z",L,H,T[0]=='D'?0U:T[0]=='G'?1U:2U,Op::K}
#define MONEY_TEXT(T) T "U?$char_traits@" T "@std@@V?$allocator@" T "@2@@2@"
#define MONEY_OUTPUTS(T,first) \
    MONEY_OUTPUT(T,"_Rep",MoneyRepeat,T "I",T "_K",first,90), \
    MONEY_OUTPUT(T,"_Put",MoneySpan,"PB" T "I","PEB" T "_K",first,60), \
    MONEY_OUTPUT(T,"_Put",MoneySpan,"V?$_Ptrit@" T "HPB" T "AB" T "PA" T "AA" T "@2@I","",70,70), \
    MONEY_OUTPUT(T,"_Put",MoneySpan,"Vconst_iterator@?$basic_string@" MONEY_TEXT(T) "I","",71,71), \
    MONEY_OUTPUT(T,"_Put",MoneySpan,"V?$_String_const_iterator@" MONEY_TEXT(T) "I","V?$_String_const_iterator@" MONEY_TEXT(T) "_K",80,90)
inline constexpr Entry entries[]{OUTPUT_ENTRIES("D",60,"3"),OUTPUT_ENTRIES("G",60,"3"),OUTPUT_ENTRIES("_W",70,"4"),
    MONEY_OUTPUTS("D",60),MONEY_OUTPUTS("G",60),MONEY_OUTPUTS("_W",70)};
#undef MONEY_OUTPUTS
#undef MONEY_TEXT
#undef MONEY_OUTPUT
#undef OUTPUT_ENTRIES
#undef OUTPUT_ENTRY
#undef OUTPUT_ITER
#undef OUTPUT_OWNER
inline bool supports(const msvcp_lockit::Module& module,const Entry& entry,bool x86) {
    return !module.managed && module.version>=entry.first && module.version<=entry.last &&
           (x86 || (module.version!=70 && module.version!=71));
}
inline std::string routine(const msvcp_lockit::Module& module,const Entry& entry) {
    if(entry.op==Op::Integer || entry.op==Op::Floating)return (entry.op==Op::Integer?"iput":"fput")+std::to_string(module.version)+"_"+std::to_string(entry.kind);
    if(entry.op==Op::MoneySpan || entry.op==Op::MoneyRepeat){
        // VC7 與 VC7.1 的字串迭代器只有資料指標，兩版也使用相同的 streambuf。
        const unsigned version=module.version==71?70:module.version;
        return std::string(version<80?"npout":"mpout")+std::to_string(version)+(entry.kind?"w_":"d_")+
               (entry.op==Op::MoneySpan?"span":"repeat");
    }
    const auto profile=module.version>=110?110:module.version;
    const auto tag=entry.op==Op::Repeat?"repeat":entry.op==Op::Grouped?"group":
        entry.op==Op::Bytes && entry.kind?"bytes":"span";
    return "npout"+std::to_string(profile)+(entry.kind?"w_":"d_")+tag;
}
// 各世代緩衝區共用已實作的 sputc，窄字元與 16 位元字元的 int_type 不同。
inline constexpr std::string_view sputc(bool wide,bool x86) {
    if(wide)return x86?"?sputc@?$basic_streambuf@GU?$char_traits@G@std@@@std@@QAEGG@Z":
                        "?sputc@?$basic_streambuf@GU?$char_traits@G@std@@@std@@QEAAGG@Z";
    return x86?"?sputc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QAEHD@Z":
               "?sputc@?$basic_streambuf@DU?$char_traits@D@std@@@std@@QEAAHD@Z";
}
}
