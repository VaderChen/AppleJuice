#pragma once
#include "msvcp_streambuf_cursor.hpp"

namespace x64arm::msvcp_filebuf {
template<class Memory> void set_codecvt(const Memory& mem,typename Memory::Word buffer,typename Memory::Word facet,
        bool trivial,msvcp_streambuf::Layout layout){
    if(!trivial)msvcp_streambuf::Cursor<Memory>{mem,buffer,layout,1}.reset();
    mem.put_pointer(buffer+layout.locale()+layout.p,trivial?0:facet);
}
}
