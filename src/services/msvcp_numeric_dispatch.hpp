#pragma once
#include "msvcp_lockit_exports.hpp"

namespace x64arm::msvcp_numeric_dispatch {
// 擴充槽位向低位址成長。以較低的一槽為基址，整份映像只佔用第 35 與 34 槽。
inline constexpr std::size_t image_slot=35,image_slots=2;
static_assert(image_slot<windows_address_layout::private_code_slots);
inline constexpr auto image_address(bool x86){
    return windows_address_layout::private_code_address(x86?ExecutionMode::X86:ExecutionMode::X64,image_slot);
}
static_assert(image_address(false)+windows_address_layout::module_stride*image_slots==
              windows_address_layout::private_code_address(ExecutionMode::X64,33));
static_assert(image_address(true)+windows_address_layout::module_stride*image_slots==
              windows_address_layout::private_code_address(ExecutionMode::X86,33));
struct Entry {
    std::string_view x86, x64, value_abi;
    unsigned legacy_slot;
    bool native_wchar;
    std::string_view base_x86{},base_x64{};
    unsigned kind{};
};
#define NUM_CLASS(name,stream,T) "@?$num_" name "@" T "V?$" stream "streambuf_iterator@" T "U?$char_traits@" T "@std@@@std@@@std@@"
#define NUM_ITER(stream,T) "?AV?$" stream "streambuf_iterator@" T "U?$char_traits@" T "@std@@@2@V32@"
#define NUM_GET(T,W,A,B,S) {"?get" NUM_CLASS("get","i",T) "QBE" NUM_ITER("i",T) "0AAVios_base@2@AAHAA" A "@Z", \
    "?get" NUM_CLASS("get","i",T) "QEBA" NUM_ITER("i",T) "0AEAVios_base@2@AEAHAEA" B "@Z", "", S, W, \
    "?do_get" NUM_CLASS("get","i",T) "MBE" NUM_ITER("i",T) "0AAVios_base@2@AAHAA" A "@Z", \
    "?do_get" NUM_CLASS("get","i",T) "MEBA" NUM_ITER("i",T) "0AEAVios_base@2@AEAHAEA" B "@Z", T[0]=='D'?0U:W?2U:1U}
#define NUM_PUT(T,W,A,B,S,K) {"?put" NUM_CLASS("put","o",T) "QBE" NUM_ITER("o",T) "AAVios_base@2@" T A "@Z", \
    "?put" NUM_CLASS("put","o",T) "QEBA" NUM_ITER("o",T) "AEAVios_base@2@" T B "@Z", K, S, W, \
    "?do_put" NUM_CLASS("put","o",T) "MBE" NUM_ITER("o",T) "AAVios_base@2@" T A "@Z", \
    "?do_put" NUM_CLASS("put","o",T) "MEBA" NUM_ITER("o",T) "AEAVios_base@2@" T B "@Z", T[0]=='D'?0U:W?2U:1U}
#define NUM_MEMBERS(T,W) \
    NUM_GET(T,W,"PAX","PEAX",1), NUM_GET(T,W,"O","O",2), NUM_GET(T,W,"N","N",3), NUM_GET(T,W,"M","M",4), \
    NUM_GET(T,W,"_K","_K",5), NUM_GET(T,W,"_J","_J",6), NUM_GET(T,W,"K","K",7), NUM_GET(T,W,"J","J",8), \
    NUM_GET(T,W,"I","I",9), NUM_GET(T,W,"G","G",10), NUM_GET(T,W,"_N","_N",11), \
    NUM_PUT(T,W,"PBX","PEBX",1,"p"), NUM_PUT(T,W,"O","O",2,"d"), NUM_PUT(T,W,"N","N",3,"d"), \
    NUM_PUT(T,W,"_K","_K",4,"q"), NUM_PUT(T,W,"_J","_J",5,"q"), NUM_PUT(T,W,"K","K",6,"w"), \
    NUM_PUT(T,W,"J","J",7,"w"), NUM_PUT(T,W,"_N","_N",8,"b")
inline constexpr Entry entries[]{NUM_MEMBERS("D",false), NUM_MEMBERS("G",false), NUM_MEMBERS("_W",true)};
#undef NUM_MEMBERS
#undef NUM_PUT
#undef NUM_GET
struct MoneyEntry {
    std::string_view x86,x64;
    bool output,native_wchar;
    unsigned slot;
};
#define MONEY_CLASS(M,S,T) "?" M "@?$money_" M "@" T "V?$" S "streambuf_iterator@" T "U?$char_traits@" T "@std@@@std@@@std@@"
#define MONEY_STRING(T) "V?$basic_string@" T "U?$char_traits@" T "@std@@V?$allocator@" T "@2@@2@"
#define MONEY_GET(T,ARG,S) {MONEY_CLASS("get","i",T) "QBE" NUM_ITER("i",T) "0_NAAVios_base@2@AAHAA" ARG "@Z", \
    MONEY_CLASS("get","i",T) "QEBA" NUM_ITER("i",T) "0_NAEAVios_base@2@AEAHAEA" ARG "@Z",false,T[0]=='_',S}
#define MONEY_PUT(T,X,Y,S) {MONEY_CLASS("put","o",T) "QBE" NUM_ITER("o",T) "_NAAVios_base@2@" T X "@Z", \
    MONEY_CLASS("put","o",T) "QEBA" NUM_ITER("o",T) "_NAEAVios_base@2@" T Y "@Z",true,T[0]=='_',S}
#define MONEY_METHODS(T) MONEY_GET(T,MONEY_STRING(T),1),MONEY_GET(T,"O",2), \
    MONEY_PUT(T,"AB" MONEY_STRING(T),"AEB" MONEY_STRING(T),1),MONEY_PUT(T,"O","O",2)
inline constexpr MoneyEntry money_entries[]{MONEY_METHODS("D"),MONEY_METHODS("G"),MONEY_METHODS("_W")};
#undef MONEY_METHODS
#undef MONEY_PUT
#undef MONEY_GET
#undef MONEY_STRING
#undef MONEY_CLASS
inline bool supports(const msvcp_lockit::Module& m,const MoneyEntry& e,bool x86){
    return !m.managed && m.version<=90 && (m.version!=60 || !e.native_wchar) && (x86 || (m.version!=70 && m.version!=71));
}
inline std::string routine(const msvcp_lockit::Module& m,const MoneyEntry& e){
    return std::string(e.output?"mp":"mg")+(m.version==80?"3_":"2_")+std::to_string(e.slot);
}
#undef NUM_ITER
#undef NUM_CLASS

inline unsigned first_int64_slot(const Entry& entry) { return entry.value_abi.empty() ? 5 : 4; }

inline bool supports(const msvcp_lockit::Module& module, const Entry& entry, bool x86) {
    if (module.managed || (!x86 && (module.version == 70 || module.version == 71))) return false;
    if (module.version != 60) return true;
    const unsigned first = first_int64_slot(entry);
    return !entry.native_wchar && (!x86 || entry.legacy_slot < first || entry.legacy_slot > first + 1);
}
inline constexpr auto base_image_address(bool x86){
    constexpr unsigned slot=37;
    static_assert(slot<windows_address_layout::private_code_slots);
    return windows_address_layout::private_code_address(x86?ExecutionMode::X86:ExecutionMode::X64,slot);
}
inline bool base_supports(const msvcp_lockit::Module& module,const Entry& entry,bool x86){
    return module.version<=110 && supports(module,entry,x86);
}
inline std::string base_input_routine(unsigned version,unsigned kind,unsigned slot){
    // Windows 的 unsigned int 與 unsigned long 皆為 32 位元。
    return "ngbase"+std::to_string(version)+"_"+std::to_string(kind)+"_"+std::to_string(slot==9?7:slot);
}
inline std::string base_routine(const msvcp_lockit::Module& module,const Entry& entry){
    if(entry.value_abi.empty())return base_input_routine(module.version,entry.kind,entry.legacy_slot);
    return "npbase"+std::to_string(module.version)+"_"+std::to_string(entry.kind)+"_"+std::to_string(entry.legacy_slot);
}
// 數值與時間的輸入成員共用相同 ABI：兩個迭代器、ios、狀態參照與目的位址。
inline std::string input_routine(const msvcp_lockit::Module& module,unsigned slot) {
    return std::string(module.version==80?"ng3_":"ng2_")+std::to_string(slot);
}
inline unsigned virtual_slot(const msvcp_lockit::Module& module,const Entry& entry,bool x86){
    unsigned slot = entry.legacy_slot;
    if (module.version >= 110) slot += 2;
    if (module.version == 60 && x86 && slot > first_int64_slot(entry) + 1) slot -= 2;
    return slot;
}
inline std::string routine(const msvcp_lockit::Module& module, const Entry& entry, bool x86) {
    const auto slot=virtual_slot(module,entry,x86);
    if(entry.value_abi.empty())return input_routine(module,slot);
    std::string name = "np";
    name += module.version == 80 ? "3_" : "2_";
    return name + std::to_string(slot) + std::string(entry.value_abi);
}
}
