#pragma once
#include "msvcp_ios_words.hpp"
#include "msvcp_ios_copyfmt.hpp"

namespace x64arm::msvcp_ios {
constexpr unsigned standard_slot(Layout l){return l.version<=70?l.locale()+l.pointer_bytes:l.state()-l.pointer_bytes;}

// 舊版公開的隱式複製建構子逐一建構成員。VC6 的 locale 內嵌，其餘版本儲存指標。
template<class Memory,class Retain> inline void construct_copy(const Memory& mem,typename Memory::Word self,
        typename Memory::Word source,Layout l,Retain retain){
    mem.put_pointer(self+standard_slot(l),mem.pointer(source+standard_slot(l)));
    mem.put_count(self+l.state(),static_cast<unsigned>(mem.count(source+l.state())));
    mem.put_count(self+l.state()+4,static_cast<unsigned>(mem.count(source+l.state()+4)));
    copy_format_fields(mem,self,source,l);
    mem.put_pointer(self+word_head(l),mem.pointer(source+word_head(l)));
    mem.put_pointer(self+event_head(l),mem.pointer(source+event_head(l)));
    const auto loc=mem.pointer(source+l.locale());
    if(l.version==60 && loc)retain(loc);
    mem.put_pointer(self+l.locale(),loc);
}
}
