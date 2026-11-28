#pragma once
#include "msvcp_ios_state.hpp"

namespace x64arm::msvcp_ios {
enum class CopyFormat {None,Base,Typed,AssignBase,AssignTyped};

template<class Memory>
inline void copy_tie_fill(const Memory& mem,typename Memory::Word target,typename Memory::Word source,Layout l,unsigned width){
    mem.put_pointer(target+l.tie(),mem.pointer(source+l.tie()));
    mem.write_unit(target+l.fill(),width,mem.read_unit(source+l.fill(),width));
}

template<class Memory>
inline void before_copyfmt(const Memory& mem,typename Memory::Word target,typename Memory::Word source,Layout l,CopyFormat op,unsigned width){
    if(op==CopyFormat::Typed)copy_tie_fill(mem,target,source,l,width);
    if(op==CopyFormat::AssignBase || op==CopyFormat::AssignTyped)
        mem.put_count(target+l.state(),static_cast<unsigned>(mem.count(source+l.state())));
}

template<class Memory>
inline void after_copyfmt(const Memory& mem,typename Memory::Word target,typename Memory::Word source,Layout l,CopyFormat op,unsigned width){
    // VC6 的 basic_ios::operator= 先指定基底，再依宣告順序複製成員。
    if(op==CopyFormat::AssignTyped){
        mem.put_pointer(target+l.buffer(),mem.pointer(source+l.buffer()));
        copy_tie_fill(mem,target,source,l,width);
    }
}

template<class Memory>
inline void copy_format_fields(const Memory& mem,typename Memory::Word target,typename Memory::Word source,Layout l){
    mem.put_count(target+l.flags(),static_cast<unsigned>(mem.count(source+l.flags())));
    mem.put_number(target+l.precision(),l.count_bytes(),mem.number(source+l.precision(),l.count_bytes()));
    mem.put_number(target+l.width(),l.count_bytes(),mem.number(source+l.width(),l.count_bytes()));
}

template<class Memory>
inline typename Memory::Word format_locale(const Memory& mem,typename Memory::Word object,Layout l){
    return l.version==60?object+l.locale():mem.pointer(object+l.locale());
}

template<class Memory>
inline bool direct_copyfmt(const Memory& mem,typename Memory::Word target,typename Memory::Word source,Layout l){
    const auto head=l.width()+l.count_bytes();
    if(mem.pointer(target+head) || mem.pointer(target+head+l.pointer_bytes) ||
       mem.pointer(source+head) || mem.pointer(source+head+l.pointer_bytes))return false;
    const unsigned offset=l.version>=140?l.pointer_bytes:0U;
    return mem.pointer(format_locale(mem,target,l)+offset)==mem.pointer(format_locale(mem,source,l)+offset);
}
}
