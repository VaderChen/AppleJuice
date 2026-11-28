#pragma once
#include "msvcp_streambuf_cursor.hpp"

namespace x64arm::msvcp_filebuf {
// VC8 前另有轉碼狀態及轉換字串指標，VC7.0 另在 FILE* 前內嵌 locale。
struct Layout {
    unsigned version,p,unit;
    constexpr unsigned align(unsigned n,unsigned a)const{return (n+a-1)&~(a-1);}
    constexpr msvcp_streambuf::Layout buffer()const{return {p,msvcp_streambuf::has_lock(version)};}
    constexpr unsigned codecvt()const{return buffer().locale()+p;}
    constexpr unsigned putback()const{return codecvt()+p+(version<80?4U:0U);}
    constexpr unsigned wrote()const{
        const unsigned after=codecvt()+p;
        return version<80?align(after+4+unit,p)+p:after+unit;
    }
    constexpr unsigned state()const{return align(wrote()+1,4);}
    constexpr unsigned owned()const{return state()+4;}
    constexpr unsigned file()const{return align(owned()+1,p)+(version==70?p:0);}
};
constexpr unsigned file_offset(unsigned version,unsigned p){return Layout{version,p,1}.file();}

template<class Memory> inline void initialize(const Memory& mem,typename Memory::Word self,
        typename Memory::Word file,unsigned reason,unsigned initial,Layout layout){
    mem.put_pointer(self+layout.codecvt(),0);
    mem.write_unit(self+layout.wrote(),1,0);
    mem.put_count(self+layout.state(),initial);
    mem.write_unit(self+layout.owned(),1,reason==1);
    mem.put_pointer(self+layout.file(),file);
    const msvcp_streambuf::Cursor<Memory> cursor{mem,self,layout.buffer(),layout.unit};
    cursor.reset();
    // 窄字元 filebuf 的兩側游標共用客體 _iobuf 的 _base、_ptr 和 _cnt。
    if(file && layout.unit==1){
        for(unsigned output=0;output<2;++output)cursor.bind(output,file+2*layout.p,file,file+layout.p);
    }
}
}
