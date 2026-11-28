#pragma once
#include "msvcp_lockit_exports.hpp"

namespace x64arm::msvcp_num_put_formats {
enum class Operation {Integer, IntegerChar, Floating};
struct Entry {
    std::string_view x86,x64;
    unsigned first,last;
    Operation operation;
};
#define NUM_FORMAT_OWNER(T) "@?$num_put@" T "V?$ostreambuf_iterator@" T "U?$char_traits@" T "@std@@@std@@@std@@"
#define NUM_FORMAT(T,F,X86,X64,first,last,op) \
    {"?" F NUM_FORMAT_OWNER(T) X86,"?" F NUM_FORMAT_OWNER(T) X64,first,last,Operation::op}
#define NUM_FORMATS(T,minver) \
    NUM_FORMAT(T,"_Ffmt","KAPADPADDH@Z","KAPEADPEADDH@Z",minver,70,Floating), \
    NUM_FORMAT(T,"_Ifmt","KAPADPADPBDH@Z","KAPEADPEADPEBDH@Z",70,70,Integer), \
    NUM_FORMAT(T,"_Ffmt","ABAPADPADDH@Z","AEBAPEADPEADDH@Z",71,140,Floating), \
    NUM_FORMAT(T,"_Ifmt","ABAPADPADPBDH@Z","AEBAPEADPEADPEBDH@Z",71,140,Integer)
#define VC6_INTEGERS(T) \
    NUM_FORMAT(T,"_Ifmt","KAPADPADDH@Z","KAPEADPEADDH@Z",60,60,IntegerChar), \
    {{}, "?_Ifmt" NUM_FORMAT_OWNER(T) "KAPEADPEADPEBDH@Z",60,60,Operation::Integer}
inline constexpr Entry entries[]{
    NUM_FORMATS("D",60), NUM_FORMATS("G",60), NUM_FORMATS("_W",70),
    VC6_INTEGERS("D"), VC6_INTEGERS("G")
};
#undef VC6_INTEGERS
#undef NUM_FORMATS
#undef NUM_FORMAT
#undef NUM_FORMAT_OWNER
inline bool supports(const msvcp_lockit::Module& module,const Entry& entry,bool win32) {
    return !module.managed && module.version>=entry.first && module.version<=entry.last &&
        (win32 ? !entry.x86.empty() : (module.version!=70 && module.version!=71));
}
inline std::string_view routine(const msvcp_lockit::Module& module,const Entry& entry) {
    if(entry.operation==Operation::IntegerChar)return "guest_num_put_integer_char";
    if(entry.operation==Operation::Integer)
        return module.version<=70?"guest_num_put_integer_static":"guest_num_put_integer_member";
    if(module.version<=70)return "guest_num_put_float_static";
    if(module.version<=80)return "guest_num_put_float_legacy";
    if(module.version<=100)return "guest_num_put_float_hex";
    if(module.version<140)return "guest_num_put_float_upper";
    return "guest_num_put_float_current";
}
}
