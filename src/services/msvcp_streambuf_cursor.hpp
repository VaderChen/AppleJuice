#pragma once

namespace x64arm::msvcp_streambuf {
// VC7～VC10 在虛擬表之後多一個鎖指標。兩側的剩餘數量即使在 Win64 也都是 32 位元。
struct Layout {
    unsigned p;
    bool lock;
    constexpr unsigned first(bool put=false)const{return (1U+unsigned(lock)+unsigned(put))*p;}
    constexpr unsigned first_indirect(bool put=false)const{return first(put)+2*p;}
    constexpr unsigned next(bool put=false)const{return first(put)+4*p;}
    constexpr unsigned next_indirect(bool put=false)const{return first(put)+6*p;}
    constexpr unsigned count(bool put=false)const{return (9U+unsigned(lock))*p+(put?4U:0U);}
    constexpr unsigned count_indirect(bool put=false)const{return count()+8+(put?p:0U);}
    constexpr unsigned locale()const{return count_indirect()+2*p;}
};
constexpr bool has_lock(unsigned version){return version>=70 && version<=100;}
template<class Memory> struct Cursor {
    using Word=typename Memory::Word;
    const Memory& mem;
    Word self;
    Layout layout;
    unsigned width;
    Word slot(unsigned offset)const{return mem.pointer(self+offset);}
    Word first(bool put)const{return mem.pointer(slot(layout.first_indirect(put)));}
    Word next(bool put)const{return mem.pointer(slot(layout.next_indirect(put)));}
    int count(bool put)const{return mem.count(slot(layout.count_indirect(put)));}
    Word end(bool put)const{return next(put)+Word(count(put))*width;}
    int available(bool put)const{return next(put)?count(put):0;}
    void bind(bool put,Word first_slot,Word next_slot,Word count_slot)const{
        mem.put_pointer(self+layout.first_indirect(put),first_slot);
        mem.put_pointer(self+layout.next_indirect(put),next_slot);
        mem.put_pointer(self+layout.count_indirect(put),count_slot);
    }
    void reset()const{
        for(unsigned side=0;side<2;++side){
            bind(side,self+layout.first(side),self+layout.next(side),self+layout.count(side));
            mem.put_pointer(self+layout.first(side),0);
            mem.put_pointer(self+layout.next(side),0);
            mem.put_count(self+layout.count(side),0);
        }
    }
    void set(bool put,Word start,Word current,Word last)const{
        // 以碼元計數，允許外部槽保存負的剩餘量。先算距離，避免對不相屬的 C++ 指標做減法。
        const auto distance=last>=current?unsigned((last-current)/width):0U-unsigned((current-last)/width);
        mem.put_pointer(slot(layout.first_indirect(put)),start);
        mem.put_pointer(slot(layout.next_indirect(put)),current);
        mem.put_count(slot(layout.count_indirect(put)),distance);
    }
    struct Area {Word begin,current;int remaining;};
    Area area(bool put)const{return {first(put),next(put),count(put)};}
    void write_area(bool put,Area value)const{
        mem.put_pointer(slot(layout.first_indirect(put)),value.begin);
        mem.put_pointer(slot(layout.next_indirect(put)),value.current);
        mem.put_count(slot(layout.count_indirect(put)),static_cast<unsigned>(value.remaining));
    }
    void copy_areas(const Cursor& other)const{
        write_area(true,other.area(true));
        write_area(false,other.area(false));
    }
    void swap_areas(const Cursor& other,bool snapshot_get)const{
        const auto output=area(true);
        Area input{};
        if(snapshot_get)input=area(false);
        write_area(true,other.area(true));other.write_area(true,output);
        if(!snapshot_get)input=area(false);
        write_area(false,other.area(false));other.write_area(false,input);
    }
    void swap(const Cursor& other)const{
        if(self==other.self)return;
        swap_areas(other,true);
        const auto left=slot(layout.locale()),right=other.slot(layout.locale());
        mem.put_pointer(self+layout.locale(),right);
        mem.put_pointer(other.self+layout.locale(),left);
    }
    Word advance(bool put,int delta,bool return_new)const{
        const Word n=slot(layout.count_indirect(put));
        mem.put_count(n,unsigned(mem.count(n))-unsigned(delta));
        const Word position=slot(layout.next_indirect(put)),old=mem.pointer(position);
        const Word updated=old+Word(delta)*width;
        mem.put_pointer(position,updated);
        return return_new?updated:old;
    }
};
}
