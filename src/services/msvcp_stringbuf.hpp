#pragma once
#include "msvcp_streambuf_cursor.hpp"

namespace x64arm::msvcp_stringbuf {
// 非虛擬基底由 vbptr 與 istream::gcount 組成，後面才是內嵌 stringbuf。
enum class Owner : unsigned {Buffer,Output,Input,Both};
enum class Method {Buffer,Get,Set,Init,Tidy,Mode,Underflow,Overflow,Putback,Seekoff,Seekpos,Destroy,DestroyVirtual,ConstructMode,ConstructString,ConstructDefault};
constexpr bool constructing(Method m){return m==Method::ConstructMode || m==Method::ConstructString || m==Method::ConstructDefault;}
constexpr unsigned offset(Owner owner,unsigned pointer_bytes){return static_cast<unsigned>(owner)*pointer_bytes;}
constexpr unsigned mode(unsigned version,unsigned open){
    const unsigned access=((open&1)?0U:4U)|((open&2)?0U:2U);
    return access | (version>=71?(open&8U):0U) | (version>=80 && (open&4U)?16U:0U);
}
template<class Memory> struct Buffer {
    using Word=typename Memory::Word;
    msvcp_streambuf::Cursor<Memory> cursor;
    unsigned version;
    Word extension()const{return cursor.self+cursor.layout.locale()+cursor.layout.p;}
    Word high()const{return extension()+(version==60?cursor.layout.p:0);}
    Word flags()const{return high()+cursor.layout.p+(version==60?4:0);}
    unsigned eof()const{return cursor.width==1?~0U:0xffffU;}
    Word written_end()const{
        auto last=cursor.mem.pointer(high());
        if(const Word out=cursor.next(true);out>last){
            last=out;cursor.mem.put_pointer(high(),last);
        }
        return last;
    }
    unsigned underflow()const{
        const Word at=cursor.next(false);
        if(!at)return eof();
        if(cursor.count(false)<=0){
            if((cursor.mem.count(flags())&4) || !cursor.next(true))return eof();
            const Word last=cursor.mem.pointer(high()),put=cursor.next(true);
            if(at>=put && at>=last)return eof();
            cursor.set(false,cursor.first(false),at,written_end());
        }
        return cursor.mem.read_unit(at,cursor.width);
    }
    unsigned putback(unsigned ch)const{
        const Word at=cursor.next(false);
        if(at<=cursor.first(false))return eof();
        const Word prev=at-cursor.width;
        const auto unit=ch&(cursor.width==1?255U:65535U);
        if(ch!=eof() && (cursor.mem.count(flags())&2) && cursor.mem.read_unit(prev,cursor.width)!=unit)return eof();
        cursor.advance(false,-1,false);
        if(ch!=eof())cursor.mem.write_unit(prev,cursor.width,unit);
        return ch==eof()?0:ch;
    }
    template<class Grow> unsigned overflow(unsigned ch,Grow grow)const{
        const auto state=static_cast<unsigned>(cursor.mem.count(flags()));
        if(version>=71 && (state&8) && cursor.next(true)){
            const Word last=cursor.mem.pointer(high());
            if(cursor.next(true)<last)cursor.set(true,cursor.first(true),last,cursor.end(true));
        }
        if(ch==eof())return 0;
        if(cursor.available(true)<=0){
            if(state&2)return eof();
            return grow(ch);
        }
        cursor.mem.write_unit(cursor.advance(true,1,false),cursor.width,ch);
        return ch;
    }
    // fpos 以字元計數；更新讀寫位置時各自保留結尾，seek 不擴充緩衝區。
    long long seek(long long displacement,unsigned origin,unsigned which)const{
        const Word last=written_end(),first=cursor.first(false);
        const bool read=(which&1U) && cursor.next(false),write=(which&2U) && cursor.next(true);
        if((!read && !write) || last<first)return -1;
        const Word length=(last-first)/cursor.width;
        Word base=0;
        if(origin==2)base=length;
        else if(origin==1){
            if(read && (which&2U))return -1;
            base=(cursor.next(!read)-first)/cursor.width;
        }else if(origin!=0)return -1;
        const auto magnitude=displacement<0?0ULL-static_cast<unsigned long long>(displacement):static_cast<unsigned long long>(displacement);
        if(displacement<0 && magnitude>base)return -1;
        if(displacement>=0 && (base>length || magnitude>length-base))return -1;
        const Word dest=displacement<0?base-static_cast<Word>(magnitude):base+static_cast<Word>(magnitude);
        if(dest>length)return -1;
        const Word at=first+dest*cursor.width;
        if(read)cursor.set(false,first,at,cursor.end(false));
        if(write)cursor.set(true,cursor.first(true),at,cursor.end(true));
        return static_cast<long long>(dest);
    }
    template<class String> void read(String target)const{
        const auto state=static_cast<unsigned>(cursor.mem.count(flags()));
        Word first=0,last=0;
        if(!(state&2) && cursor.next(true)){
            first=cursor.first(true);
            const auto pos=cursor.next(true),saved=cursor.mem.pointer(high());
            last=pos>saved?pos:saved;
        }else if(!(state&4) && cursor.next(false)){
            first=cursor.first(false);last=cursor.end(false);
        }
        target.initialize();target.assign_span(first,(last-first)/cursor.width);
    }
    template<class Release> void tidy(Release release)const{
        const auto state=static_cast<unsigned>(cursor.mem.count(flags()));
        if(state&1)release(cursor.first(false));
        if(version!=60){cursor.set(false,0,0,0);cursor.set(true,0,0,0);}
        cursor.mem.put_pointer(high(),0);cursor.mem.put_count(flags(),state&~1U);
    }
    template<class Heap> bool initialize(Word source,Word length,unsigned state,Heap& heap)const{
        install(0,0,state);
        if(!length || (state&6)==6)return true;
        if(length>heap.largest/cursor.width)return false;
        const Word bytes=length*cursor.width;
        const Word storage=heap.allocate(bytes);
        if(!storage)return false;
        try{
            heap.move(storage,source,bytes);install(storage,length,state);
        }catch(...){heap.release(storage);throw;}
        return true;
    }
    // 呼叫者完成配置與複製後發布指標，保留綁定在外部的游標槽。
    void install(Word storage,Word length,unsigned state)const{
        const auto end=storage+length*cursor.width;
        if(version==60){
            cursor.mem.put_pointer(extension(),0);
            cursor.mem.put_count(high()+cursor.layout.p,32);
        }
        cursor.mem.put_pointer(high(),end);
        cursor.mem.put_count(flags(),state|(storage?1U:0U));
        if(!storage){
            cursor.set(false,0,0,0);cursor.set(true,0,0,0);return;
        }
        if(!(state&4))cursor.set(false,storage,storage,end);
        else cursor.set(false,storage,version==60?storage:0,storage);
        if(!(state&2))cursor.set(true,storage,version>=80 && (state&16)?end:storage,end);
        else cursor.set(true,0,0,0);
    }
};
}
