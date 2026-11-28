#pragma once
#include "msvcp_filebuf_layout.hpp"
#include "msvcp_stringbuf.hpp"
#include <string>
#include <string_view>

namespace x64arm::msvcp_fstream {
using msvcp_stringbuf::Owner;
// 基底的 vbptr 到 basic_ios 之間依序為串流成員及完整 filebuf。
constexpr unsigned ios_displacement(Owner owner,bool output_side,unsigned version,unsigned p){
    const auto secondary=owner==Owner::Both && output_side?msvcp_stringbuf::offset(Owner::Input,p):0;
    return msvcp_stringbuf::offset(owner,p)+msvcp_filebuf::file_offset(version,p)+p-secondary;
}
inline std::string vbtable_name(Owner owner,bool output_side,std::string_view unit){
    const std::string type(unit);
    const auto traits=type+"U?$char_traits@"+type+"@std@@@";
    const auto stream=owner==Owner::Input?"ifstream":owner==Owner::Output?"ofstream":"fstream";
    auto name=std::string("??_8?$basic_")+stream+"@"+traits+"std@@7B";
    if(owner==Owner::Both)name+=std::string("?$basic_")+(output_side?"ostream":"istream")+"@"+traits+"1@";
    return name+'@';
}
}
