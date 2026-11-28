#pragma once
#include "msvcp_lockit_exports.hpp"

// 這些受控 DLL 入口使用原生 cdecl。VC8 的受控 _Stof 與 _Stold 各多一個錯誤指標。
namespace x64arm::msvcp_sto {
using std::string_view;
struct Entry {
    string_view plain, win32, win64, routine;
    unsigned arguments;
};
constexpr Entry entries[]{
    {"_Stopfx","?_Stopfx@@YAHPAPBDPAPAD@Z","?_Stopfx@@YAHPEAPEBDPEAPEAD@Z","prefix",2},
    {"_Stoflt","?_Stoflt@@YAHPBD0PAPADQAJH@Z","?_Stoflt@@YAHPEBD0PEAPEADQEAJH@Z","decimal",5},
    {"_Stoxflt","?_Stoxflt@@YAHPBD0PAPADQAJH@Z","?_Stoxflt@@YAHPEBD0PEAPEADQEAJH@Z","hexadecimal",5},
    {"","?_Stod@@YANPBDPAPADJ@Z","?_Stod@@YANPEBDPEAPEADJ@Z","narrow_double",3},
    {"","?_Stodx@@YANPBDPAPADJPAH@Z","?_Stodx@@YANPEBDPEAPEADJPEAH@Z","narrow_double_checked",4},
    {"","?_Stof@@YAMPBDPAPADJPAH@Z","?_Stof@@YAMPEBDPEAPEADJPEAH@Z","narrow_float_checked",4},
    {"","?_Stofx@@YAMPBDPAPADJPAH@Z","?_Stofx@@YAMPEBDPEAPEADJPEAH@Z","narrow_float_checked",4},
    {"","?_Stold@@YAOPBDPAPADJPAH@Z","?_Stold@@YAOPEBDPEAPEADJPEAH@Z","narrow_double_checked",4},
    {"","?_Stoldx@@YAOPBDPAPADJPAH@Z","?_Stoldx@@YAOPEBDPEAPEADJPEAH@Z","narrow_double_checked",4},
    {"_Stod",{},{},"narrow_double",3},{"_Stodx",{},{},"narrow_double_checked",4},
    {"_Stof",{},{},"narrow_float",3},{"_Stofx",{},{},"narrow_float_checked",4},
    {"_Stold",{},{},"narrow_double",3},{"_Stoldx",{},{},"narrow_double_checked",4},
    {"_Stolx","?_Stolx@@YAJPBDPAPADHPAH@Z","?_Stolx@@YAJPEBDPEAPEADHPEAH@Z","integer_lx",4},
    {"_Stoul","?_Stoul@@YAKPBDPAPADH@Z","?_Stoul@@YAKPEBDPEAPEADH@Z","integer_ul",3},
    {"_Stoulx","?_Stoulx@@YAKPBDPAPADHPAH@Z","?_Stoulx@@YAKPEBDPEAPEADHPEAH@Z","integer_ulx",4},
    {"_Stoll",{},{},"integer_ll",3},{"_Stollx",{},{},"integer_llx",4},
    {"_Stoull",{},{},"integer_ull",3},{"_Stoullx",{},{},"integer_ullx",4},
    {"_WStod",{},{},"wide_double",3},{"_WStodx",{},{},"wide_double_checked",4},
    {"_WStof",{},{},"wide_float",3},{"_WStofx",{},{},"wide_float_checked",4},
    {"_WStold",{},{},"wide_double",3},{"_WStoldx",{},{},"wide_double_checked",4}
};
constexpr string_view spelling(const msvcp_lockit::Module& module,const Entry& e,bool x86){
    if(module.managed)return module.version==80?(x86?e.win32:e.win64):string_view{};
    if(e.routine.starts_with("narrow_"))return module.version>=80?e.plain:string_view{};
    if(e.routine.starts_with("integer_")){
        const unsigned first=e.plain.find("ll")==string_view::npos?80U:90U;
        return module.version>=first?e.plain:string_view{};
    }
    if(e.plain.starts_with("_W"))return module.version==140?e.plain:string_view{};
    return module.version==80 || module.version==110 || module.version==120?e.plain:string_view{};
}
inline const Entry* find(string_view name){
    if(!(name.starts_with("_Sto") || name.starts_with("?_Sto") || name.starts_with("_WSto")))return nullptr;
    for(const auto& e:entries)if(e.plain==name || e.win32==name || e.win64==name)return &e;
    return nullptr;
}
inline std::string routine(string_view dll,const Entry& entry){
    return std::string(entry.routine)+std::to_string(msvcp_lockit::module(dll)->version);
}
}
