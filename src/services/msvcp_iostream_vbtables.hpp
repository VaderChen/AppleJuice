#pragma once
#include "msvcp_iostream_layout.hpp"
#include <string>
#include <string_view>

namespace x64arm::msvcp_iostream {
inline std::string vbtable_name(Owner owner,bool output_side,std::string_view unit){
    const std::string type(unit),traits=type+"U?$char_traits@"+type+"@std@@@";
    const auto stream=owner==Owner::Input?"istream":owner==Owner::Output?"ostream":"iostream";
    auto name=std::string("??_8?$basic_")+stream+"@"+traits+"std@@7B";
    if(owner==Owner::Both)name+=std::string("?$basic_")+(output_side?"ostream":"istream")+"@"+traits+"1@";
    return name+'@';
}
}
