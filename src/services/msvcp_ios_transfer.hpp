#pragma once
#include "msvcp_ios_access.hpp"

namespace x64arm::msvcp_ios {
enum class Transfer {None,BaseSwap,IosSwap,IosMove,StreamSwap,InputSwap};

// VC10 起的交換成員只轉移欄位持有權。串流的虛擬基底依各自的 vbtable 計算。
template<class Memory>
inline void transfer(const Memory& memory,typename Memory::Word self,typename Memory::Word other,
                     Layout layout,Transfer operation,unsigned character_bytes){
    using Word=typename Memory::Word;
    if(self==other)return;
    const bool stream=operation==Transfer::StreamSwap || operation==Transfer::InputSwap;
    const auto ios_base=[&](Word object)->Word {
        return stream?object+static_cast<Word>(memory.count(memory.pointer(object)+4)):object;
    };
    const Word left=ios_base(self),right=ios_base(other);
    const auto swap_field=[&](unsigned offset,unsigned bytes){
        const auto old=memory.number(left+offset,bytes);
        memory.put_number(left+offset,bytes,memory.number(right+offset,bytes));
        memory.put_number(right+offset,bytes,old);
    };
    const auto p=layout.pointer_bytes;
    if(operation==Transfer::IosMove){
        memory.put_pointer(left+layout.buffer(),0);
        memory.put_pointer(left+layout.tie(),0);
    }
    swap_field(layout.state(),4);
    swap_field(layout.state()+4,4);
    swap_field(layout.flags(),4);
    swap_field(layout.precision(),8);
    swap_field(layout.width(),8);
    const unsigned array=layout.width()+8;
    swap_field(array,p);
    swap_field(array+p,p);
    swap_field(array+2*p,p);
    if(operation!=Transfer::BaseSwap){
        const auto fill=memory.read_unit(left+layout.fill(),character_bytes);
        memory.write_unit(left+layout.fill(),character_bytes,memory.read_unit(right+layout.fill(),character_bytes));
        memory.write_unit(right+layout.fill(),character_bytes,fill);
        swap_field(layout.tie(),p);
    }
    if(operation==Transfer::InputSwap){
        const auto count=memory.number(self+8,8);
        memory.put_number(self+8,8,memory.number(other+8,8));
        memory.put_number(other+8,8,count);
    }
}
}
