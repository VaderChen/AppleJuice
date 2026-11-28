#pragma once
#include "msvcp_streambuf_cursor.hpp"

namespace x64arm::msvcp_streambuf {
// 存取透過物件綁定的槽。每次虛擬呼叫返回後都重新取值，衍生類別可以在回呼內更換整個緩衝區。
template<class Memory> struct BufferedIO {
    using Word=typename Memory::Word;
    Cursor<Memory> cursor;
    unsigned read(Word address)const{return cursor.mem.read_unit(address,cursor.width);}
    unsigned peek()const{return read(cursor.next(false));}
    unsigned take()const{return read(cursor.advance(false,1,false));}
    void put(unsigned value)const{cursor.mem.write_unit(cursor.advance(true,1,false),cursor.width,value);}
    bool putback(bool match,unsigned wanted,unsigned& result)const{
        const Word current=cursor.next(false);
        if(!current || current<=cursor.first(false))return false;
        if(match && read(current-cursor.width)!=wanted)return false;
        result=read(cursor.advance(false,-1,true));
        return true;
    }
    unsigned copy_buffered(bool output,Word external,unsigned long long remaining)const{
        const int available=cursor.available(output);
        if(available<=0)return 0;
        const auto count=remaining<unsigned(available)?static_cast<unsigned>(remaining):static_cast<unsigned>(available);
        const Word bytes=Word(count)*cursor.width,current=cursor.next(output);
        cursor.mem.move(output?current:external,output?external:current,bytes);
        cursor.advance(output,static_cast<int>(count),false);
        return count;
    }
};
}
