#pragma once
#include "msvcp_string_abi.hpp"

// VC6 的共用計數與 VC7～9 的短字串以同一套操作維護。Memory 只負責存取客體與更換配置。
namespace x64arm::msvcp_string_storage {
template<bool Shared,class Memory> struct String {
    using Word=typename Memory::Word;
    Memory& mem;
    Word self;
    Word storage() const {return self+mem.word_bytes;}
    Word size_slot() const {return storage()+(Shared?mem.word_bytes:16);}
    Word size() const {return mem.word(size_slot());}
    Word capacity() const {return mem.word(size_slot()+mem.word_bytes);}
    Word local_capacity() const {return 16/mem.width-1;}
    Word maximum() const {return msvcp_string_abi::maximum(mem.largest,mem.width,Shared);}
    Word data() const {return Shared || capacity()>local_capacity()?mem.word(storage()):storage();}
    bool shared_buffer() const {
        if constexpr(!Shared)return false;
        const Word address=data();
        if(!address)return false;
        const unsigned count=mem.byte(address-1);
        return count && count!=255;
    }
    void eos(Word n) const {
        if(n>capacity())mem.range_error();
        mem.put_unit(data()+n*mem.width,0);
        mem.put_word(size_slot(),n);
    }
    void tidy(bool built,Word keep=0) const {
        if constexpr(Shared){
            const Word address=built?mem.word(storage()):0;
            if(address){
                const unsigned refs=mem.byte(address-1);
                if(refs && refs!=255)mem.put_byte(address-1,refs-1);
                else mem.release(address-mem.width);
            }
            mem.put_word(storage(),0);
            mem.put_word(size_slot(),0);
            mem.put_word(size_slot()+mem.word_bytes,0);
        }else{
            if(keep>local_capacity())mem.range_error();
            if(built && capacity()>local_capacity()){
                const Word old=mem.word(storage());
                if(keep)mem.move(storage(),old,keep*mem.width);
                mem.release(old);
            }
            mem.put_word(size_slot()+mem.word_bytes,local_capacity());
            eos(keep);
        }
    }
    void initialize() const {
        mem.put_word(self,0);
        tidy(false);
    }
    bool grow(Word n,bool trim) const {
        if(n>maximum())mem.length_error();
        if constexpr(Shared){
            if(shared_buffer()){
                if(n)mem.relocate(self,n,true);
                else tidy(true);
                return n!=0;
            }
            if(!n){
                if(trim)tidy(true);
                else if(data())eos(0);
            }else if(trim && (capacity()>31 || n>capacity())){
                tidy(true);
                mem.relocate(self,n,true);
            }else if(n>capacity())mem.relocate(self,n,true);
        }else{
            if(n>capacity())mem.relocate(self,n,false);
            else if(trim && n<=local_capacity())tidy(true,n<size()?n:size());
            else if(!n)eos(0);
        }
        return n!=0;
    }
    void copy_capacity(Word n,Word keep=0) const {
        if(n>maximum())mem.length_error();
        if constexpr(Shared){
            mem.relocate(self,n,true);
        }else{
            const Word cap=capacity();
            if(keep>(cap>n?cap:n))mem.length_error();
            if(grow(n,false))eos(keep);
        }
    }
    void reserve(Word n) const {
        if constexpr(Shared){if(n>capacity())grow(n,false);}
        else if(n>=size())grow(n,true);
    }
    void resize(Word n,unsigned value) const {
        if(n>maximum())mem.length_error();
        const Word old=size();
        if(n<=old){
            // 可含零碼元。縮短共用字串前依長度分離，使仍存在的所有者保有原資料。
            if constexpr(Shared){if(shared_buffer())grow(old,false);}
            if(n!=old)eos(n);
            return;
        }
        grow(n,false);
        mem.fill(data()+old*mem.width,n-old,value);
        eos(n);
    }
    void push(unsigned value) const {
        const Word n=size();
        if(n>=maximum())mem.length_error();
        resize(n+1,value);
    }
    void fill_at(Word pos,Word count,unsigned value) const {
        if(pos>capacity() || count>capacity()-pos)mem.range_error();
        mem.fill(data()+pos*mem.width,count,value);
    }
    void swap(Word other) const {
        if(other==self)return;
        // 只交換資料、長度和容量。配置器與物件各自的迭代器身分留在原位置。
        for(Word offset=mem.word_bytes;offset<=size_slot()-self+mem.word_bytes;offset+=mem.word_bytes){
            const Word left=mem.word(self+offset),right=mem.word(other+offset);
            mem.put_word(self+offset,right);
            mem.put_word(other+offset,left);
        }
    }
    void assign_span(Word source,Word n) const {
        if(grow(n,Shared)){
            mem.move(data(),source,n*mem.width);
            eos(n);
        }
    }
    void assign_fill(Word n,unsigned value) const {
        if(grow(n,Shared)){
            mem.fill(data(),n,value);
            eos(n);
        }
    }
    void assign_text(Word source) const {
        Word n=0;
        while(mem.unit(source+n*mem.width)){
            if(n==maximum())mem.length_error();
            ++n;
        }
        assign_span(source,n);
    }
    void assign_slice(Word source,Word at,Word count) const {
        const String from{mem,source};
        const Word length=from.size();
        if(at>length)mem.range_error();
        if(count>length-at)count=length-at;
        const Word start=from.data();
        if constexpr(Shared){
            if(count && count==length){
                const unsigned refs=mem.byte(start-1);
                if(refs<254){
                    mem.put_byte(start-1,refs+1);
                    mem.put_word(storage(),start);
                    mem.put_word(size_slot(),length);
                    mem.put_word(size_slot()+mem.word_bytes,from.capacity());
                    return;
                }
            }
        }
        assign_span(start+at*mem.width,count);
    }
    void assign_range(Word first,Word last) const {
        if(last<first || (last-first)%mem.width)mem.range_error();
        assign_span(first,(last-first)/mem.width);
        // VC6 的迭代器建構會取得可寫迭代器來填值。
        if constexpr(Shared){if(first!=last)mem.put_byte(data()-1,255);}
    }
    void assign_iterators(Word left_owner,Word first,Word right_owner,Word last) const {
        if(left_owner!=right_owner || !left_owner){
            if(!left_owner && !right_owner && !first && !last)return;
            mem.range_error();
        }
        const String from{mem,left_owner};
        const Word start=from.data();
        if(first<start || last<first || (first-start)%mem.width || (last-start)/mem.width>from.size())mem.range_error();
        assign_range(first,last);
    }
    void freeze() const {
        if(shared_buffer())grow(size(),false);
        if(const Word address=data())mem.put_byte(address-1,255);
    }
    void split() const {
        if(!shared_buffer())return;
        const Word old=data();
        tidy(true);
        assign_text(old);
    }
};
}
