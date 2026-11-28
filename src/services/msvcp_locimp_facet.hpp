#pragma once
#include <string_view>

namespace x64arm::msvcp_locimp {
struct Attachment {
    std::string_view win32, win64;
    bool member;
};
inline constexpr Attachment attachments[]{
    {"?_Addfac@_Locimp@locale@std@@AAEXPAVfacet@23@I@Z",
     "?_Addfac@_Locimp@locale@std@@AEAAXPEAVfacet@23@_K@Z",true},
    {"?_Locimp_Addfac@_Locimp@locale@std@@CAXPAV123@PAVfacet@23@I@Z",
     "?_Locimp_Addfac@_Locimp@locale@std@@CAXPEAV123@PEAVfacet@23@_K@Z",false}
};
inline const Attachment* attachment(unsigned ver,std::string_view name){
    if(ver<70 || ver>110 || (!name.starts_with("?_Addfac@_Locimp@") && !name.starts_with("?_Locimp_Addfac@")))return nullptr;
    for(const auto& item:attachments)if((item.member || ver>=80) && (item.win32==name || item.win64==name))return &item;
    return nullptr;
}
}
