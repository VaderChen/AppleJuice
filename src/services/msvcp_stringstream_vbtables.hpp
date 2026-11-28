#pragma once
#include "msvcp_stringbuf.hpp"
#include <string>
#include <string_view>

namespace x64arm::msvcp_stringbuf {
// VC6～9 的 allocator 物件占一個位元組，尾端依客體指標對齊。
constexpr unsigned buffer_size(unsigned version,unsigned p){
    const auto base=msvcp_streambuf::Layout{p,msvcp_streambuf::has_lock(version)}.locale()+p;
    const unsigned extension=p+4+1+(version==60?p+4:0);
    return (base+extension+p-1)&~(p-1);
}
constexpr unsigned ios_offset(Owner owner,unsigned version,unsigned p){
    return offset(owner,p)+buffer_size(version,p);
}
// 雙向串流有兩個 vbptr；每個位移都從所屬基底起算，兩者指向同一個 basic_ios。
constexpr unsigned ios_displacement(Owner owner,bool output_base,unsigned version,unsigned p){
    return ios_offset(owner,version,p)-(owner==Owner::Both && output_base?offset(Owner::Input,p):0);
}
inline std::string vbtable_name(Owner owner,bool output_base,std::string_view unit){
    const std::string type(unit);
    const auto traits=type+"U?$char_traits@"+type+"@std@@";
    const auto stream=owner==Owner::Input?"istringstream":owner==Owner::Output?"ostringstream":"stringstream";
    auto name=std::string("??_8?$basic_")+stream+"@"+traits+"V?$allocator@"+type+"@2@@std@@7B";
    if(owner==Owner::Both)name+=std::string("?$basic_")+(output_base?"ostream":"istream")+"@"+traits+"@1@";
    return name+'@';
}
}
