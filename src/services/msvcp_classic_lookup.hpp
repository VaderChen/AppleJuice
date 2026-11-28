#pragma once
namespace x64arm::msvcp_classic {
template<class Memory> typename Memory::Word find_facet(const Memory& m,typename Memory::Word locale,
        typename Memory::Word index,typename Memory::Word global_cell,unsigned width,bool use_global){
    using Word=typename Memory::Word;
    const auto slot=[&](Word imp)->Word{
        return index<m.pointer(imp+3*width)?m.pointer(m.pointer(imp+2*width)+index*width):0;
    };
    const Word imp=m.pointer(locale),first=slot(imp);
    if(first || !use_global || !m.byte(imp+4*width+4))return first;
    return slot(m.pointer(global_cell));
}
}
