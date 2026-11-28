#pragma once
#include "msvcp_ios_access.hpp"

namespace x64arm::msvcp_ios {
constexpr unsigned word_head(Layout l){return l.width()+l.count_bytes();}
constexpr unsigned event_head(Layout l){return word_head(l)+l.pointer_bytes;}

template<class Memory,class Allocate>
inline typename Memory::Word find_word(const Memory& mem,typename Memory::Word object,Layout l,unsigned index,Allocate allocate){
    using Word=typename Memory::Word;
    const Word head=object+word_head(l);const unsigned p=l.pointer_bytes;
    Word spare=0;
    for(Word node=mem.pointer(head);node;node=mem.pointer(node)){
        if(static_cast<unsigned>(mem.count(node+p))==index)return node;
        if(!spare && !mem.count(node+p+4) && !mem.pointer(node+p+8))spare=node;
    }
    if(spare){mem.put_count(spare+p,index);return spare;}
    const Word node=allocate(2*p+8);
    if(node){
        mem.put_pointer(node,mem.pointer(head));mem.put_count(node+p,index);
        mem.put_count(node+p+4,0);mem.put_pointer(node+p+8,0);mem.put_pointer(head,node);
    }
    return node;
}
template<class Memory,class Allocate>
inline bool register_event(const Memory& mem,typename Memory::Word object,Layout l,typename Memory::Word callback,unsigned index,Allocate allocate){
    const unsigned p=l.pointer_bytes;
    const auto node=allocate(3*p);if(!node)return false;
    const auto head=object+event_head(l);
    mem.put_pointer(node,mem.pointer(head));mem.put_count(node+p,index);
    mem.put_pointer(node+2*p,callback);mem.put_pointer(head,node);
    return true;
}
}
