#pragma once
#include "msvcp_string_compare.hpp"
#include "msvcp_string_storage.hpp"

namespace x64arm::msvcp_legacy_locale {
// VC6 的名稱使用共用字串，VC7～9 使用短字串。比較完整字串長度，匿名名稱 "*" 以物件身分判定。
template<bool Shared,class Memory>
bool equal(Memory& memory,typename Memory::Word left,typename Memory::Word right){
    if(left==right)return true;
    const auto name_offset=4*memory.word_bytes+8;
    using String=msvcp_string_storage::String<Shared,Memory>;
    const String a{memory,left+name_offset},b{memory,right+name_offset};
    const auto size=a.size();
    if(size!=b.size())return false;
    if(!size)return true;
    const auto first=a.data(),second=b.data();
    if(size==1 && memory.byte(first)=='*')return false;
    return msvcp_string_compare::order(size,size,[&](auto i){return memory.byte(first+i);},
                                                [&](auto i){return memory.byte(second+i);})==0;
}
}
