#pragma once
#include <string_view>

namespace x64arm::msvcp_legacy_locale {
enum class Operation {Adopt, Deferred, Copy, Assign, Destroy, Equal, NotEqual, Name};

struct Member {
    std::string_view win32, win64, routine;
    Operation operation;
    unsigned arguments;
};

inline constexpr Member members[]{
    {"??0locale@std@@AAE@PAV_Locimp@01@@Z","??0locale@std@@AEAA@PEAV_Locimp@01@@Z","locale_adopt",Operation::Adopt,1},
    {"??0locale@std@@QAE@W4_Uninitialized@1@@Z","??0locale@std@@QEAA@W4_Uninitialized@1@@Z","locale_deferred",Operation::Deferred,1},
    {"??0locale@std@@QAE@ABV01@@Z","??0locale@std@@QEAA@AEBV01@@Z","locale_copy",Operation::Copy,1},
    {"??4locale@std@@QAEAAV01@ABV01@@Z","??4locale@std@@QEAAAEAV01@AEBV01@@Z","locale_assign",Operation::Assign,1},
    {"??1locale@std@@QAE@XZ","??1locale@std@@QEAA@XZ","locale_destroy",Operation::Destroy,0},
    {"??8locale@std@@QBE_NABV01@@Z","??8locale@std@@QEBA_NAEBV01@@Z","locale_equal_small",Operation::Equal,1},
    {"??9locale@std@@QBE_NABV01@@Z","??9locale@std@@QEBA_NAEBV01@@Z","locale_unequal_small",Operation::NotEqual,1},
    {"?name@locale@std@@QBE?AV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@2@XZ",
     "?name@locale@std@@QEBA?AV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@2@XZ","locale_name_small",Operation::Name,1},
};
inline constexpr bool supported(unsigned version){return version>=60 && version<=90;}
inline const Member* member(unsigned version,std::string_view symbol){
    if(!supported(version) || !(symbol.starts_with("?name@locale@std@@") ||
       (symbol.starts_with("??") && symbol.substr(3).starts_with("locale@std@@"))))return nullptr;
    for(const auto& item:members)if(item.win32==symbol || item.win64==symbol)return &item;
    return nullptr;
}
inline std::string_view routine(unsigned version,const Member& item){
    if(version==60 && item.operation==Operation::Name)return "locale_name_shared";
    if(version==60 && item.operation==Operation::Equal)return "locale_equal_shared";
    if(version==60 && item.operation==Operation::NotEqual)return "locale_unequal_shared";
    return item.routine;
}
}
