#pragma once
#include "msvcp_stringbuf.hpp"

namespace x64arm::msvcp_iostream {
using msvcp_stringbuf::Owner;
constexpr unsigned align_size(unsigned size,unsigned alignment){return (size+alignment-1)&~(alignment-1);}
// VC10 起 gcount 使用 64 位元且依八位元組對齊。VC11 起 basic_ios 前另有 vtordisp。
constexpr unsigned input_size(unsigned version,unsigned p){return version<100?2*p:16U;}
constexpr unsigned ios_offset(Owner owner,unsigned version,unsigned p){
    const unsigned align=version<100?p:8U;
    const auto input=input_size(version,p);
    const unsigned size=owner==Owner::Input?input:owner==Owner::Output?p:align_size(input+p,align);
    return align_size(size+(version>=110?4U:0U),align);
}
constexpr unsigned ios_displacement(Owner owner,bool output_side,unsigned version,unsigned p){
    const auto side=owner==Owner::Both && output_side?input_size(version,p):0;
    return msvcp_iostream::ios_offset(owner,version,p)-side; // 限定名稱：Owner 來自 msvcp_stringbuf，ADL 會另找到同名的 msvcp_stringbuf::ios_offset
}
constexpr unsigned class_index(unsigned row,Owner owner,unsigned kind){
    return row*9+(static_cast<unsigned>(owner)-1)*3+kind;
}
enum class Slot : unsigned {Table,Destroy,Primary,Secondary,Default,Add,Copy,Assign,Move,Count};
inline constexpr unsigned class_count=9*9;
}
